#include <bitset>
// Renderizador GLES2 do NieR. Ver renderer.h e docs/RENDER.md.
//
// Thread do jogo (ganchos): copia o estado do device, traduz/acha os shaders (cache por hash), converte os
// streams de vértice usados pelo VS para float4 e os índices para lista de triângulos de 16 bits.
// Thread de render (única dona do contexto GL): programas, texturas (decodificação Xenos + mipmap em POT
// estática), estados fixos, desenho nos alvos internos (>= 640 de largura) e apresentação letterbox 16:9.
//
// Convenção de imagem: o VS traduzido inverte y, então cada alvo guarda a linha 0 do guest em y = 0 do GL
// (de cabeça para baixo no sentido GL). Viewport e Resolve usam o y do guest direto; a apresentação desvira.
#include "renderer.h"

#include "nier_d3d.h"
#include "xenos_texture.h"
#include "texture_gamma.h"
#include "texture_keep.h"
#include "texture_hdr8.h"
#include "constant_lod.h"
#include "cube_radiance.h"
#include "fog_filter.h"
#include "vertex_cache.h"
#include "cluster_visibility.h"
#include "third_party/meshoptimizer/meshoptimizer.h"

#include <SDL3/SDL.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#ifdef NIER_RENDER_VULKAN
#include "vk/nxgl_vk.h"  // mesmo renderizador; o "driver" GLES2 por baixo é Vulkan (nxgl)
#else
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <EGL/egl.h>
#endif

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <ctime>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <utility>
#include <functional>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

__attribute__((weak)) std::atomic<int> nier_draw_tids[4];  // lido por thread_policy.cpp
namespace nier::render {
namespace {
using namespace std::string_literals;
using Clock = std::chrono::steady_clock;
using namespace nier::d3d;

Config g_config;
GuestMemory g_mem;
std::atomic<bool> g_enabled{false};
SDL_Window* g_window = nullptr;
SDL_GLContext g_context = nullptr;
// Alternativa sem janela (PC): quando o SDL não tem GL (SDL estático do SDK host), EGL + pbuffer 1280x720.
EGLDisplay g_eglDisplay = EGL_NO_DISPLAY;
EGLSurface g_eglSurface = EGL_NO_SURFACE;
EGLContext g_eglContext = EGL_NO_CONTEXT;
bool UsingPbuffer() { return g_eglContext != EGL_NO_CONTEXT; }
bool CreatePbuffer() {
  g_eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (g_eglDisplay == EGL_NO_DISPLAY || !eglInitialize(g_eglDisplay, nullptr, nullptr)) return false;
  eglBindAPI(EGL_OPENGL_ES_API);
  const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                          EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
  EGLConfig config; EGLint n = 0;
  if (!eglChooseConfig(g_eglDisplay, attrs, &config, 1, &n) || n < 1) return false;
  const EGLint size[] = {EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE};
  g_eglSurface = eglCreatePbufferSurface(g_eglDisplay, config, size);
  const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  g_eglContext = eglCreateContext(g_eglDisplay, config, EGL_NO_CONTEXT, ctx);
  return g_eglSurface != EGL_NO_SURFACE && g_eglContext != EGL_NO_CONTEXT;
}
constexpr uint32_t kMaxInputs = 16;

// ---------------------------------------------------------------- memória guest
const uint8_t* Virtual(uint32_t address, uint32_t size) { return g_mem.virtualRead ? g_mem.virtualRead(address, size) : nullptr; }
// GPU fetches may contain an X360 physical-heap alias. The E/F alias starts
// one page into physical memory; already-physical addresses must not be masked
// again (in particular the invalid endpoint 0x20000000 must stay invalid).
uint32_t PhysicalOf(uint32_t address) {
  if(address<0x80000000u)return address;
  return (address&0x1FFFFFFFu)+(address>=0xE0000000u?0x1000u:0u);
}
// C1-K1 banco de replay: páginas de 4 KB da memória física lidas pela thread GL durante o quadro gravado
thread_local std::set<uint32_t>* t_recPages = nullptr;
std::vector<bool> g_replayPages;
const uint8_t* Physical(uint32_t address, uint32_t size) {
  address = PhysicalOf(address);
  if (t_recPages && size && uint64_t(address) + size <= 0x20000000ull) for (uint32_t pg = address >> 12; pg <= (address + size - 1) >> 12; ++pg) t_recPages->insert(pg);
  return g_mem.physicalBase && uint64_t(address) + size <= 0x20000000ull ? g_mem.physicalBase + address : nullptr;
}

using buffers::ConvertInput;

// Primitivas do guest -> lista de triângulos (índices relativos ao 1º vértice convertido).
GLenum g_triMode = GL_TRIANGLES;  // modo GL escolhido pelo último Triangulate (tira ou lista, o mais barato)
bool Triangulate(uint32_t primitive, const std::vector<uint32_t>& src, std::vector<uint16_t>& dst) {
  dst.clear();
  g_triMode = GL_TRIANGLES;
  auto add = [&](uint32_t a, uint32_t b, uint32_t c) { if (a != b && b != c && a != c) { dst.push_back(uint16_t(a)); dst.push_back(uint16_t(b)); dst.push_back(uint16_t(c)); } };
  switch (primitive) {
    case 4: for (size_t i = 0; i + 2 < src.size(); i += 3) add(src[i], src[i + 1], src[i + 2]); return true;
    case 5: for (size_t i = 2; i < src.size(); ++i) add(src[0], src[i - 1], src[i]); return true;
    case 6: {
      // Tira com reinício (0xFFFFFFFF): sai como UMA tira GL; a emenda usa vértices repetidos (degenerados) e
      // mantém a paridade do enrolamento (número par de índices entre sub-tiras).
      static bool asList = std::getenv("NIER_STRIP_AS_LIST") != nullptr;  // A/B
      // custo: tira = soma(len) + 3 por emenda; lista = 3*(len-2) por sub-tira. Tiras curtas (quads) saem em lista.
      size_t stripCost = 0, listCost = 0, subs = 0;
      for (size_t i = 0; i < src.size();) { size_t j = i; while (j < src.size() && src[j] != 0xFFFFFFFFu) ++j; if (j - i >= 3) { stripCost += j - i + (subs ? 3 : 0); listCost += 3 * (j - i - 2); ++subs; } i = j + 1; }
      if (asList || listCost <= stripCost) { size_t start = 0; for (size_t i = 0; i < src.size(); ++i) { if (src[i] == 0xFFFFFFFFu) { start = i + 1; continue; } if (i < start + 2) continue; if ((i - start) & 1) add(src[i - 1], src[i - 2], src[i]); else add(src[i - 2], src[i - 1], src[i]); } return true; }
      bool first = true;
      for (size_t i = 0; i < src.size();) {
        size_t j = i; while (j < src.size() && src[j] != 0xFFFFFFFFu) ++j;
        if (j - i >= 3) {
          if (!first) { dst.push_back(dst.back()); dst.push_back(uint16_t(src[i])); if (dst.size() & 1) dst.push_back(uint16_t(src[i])); }
          for (size_t k = i; k < j; ++k) dst.push_back(uint16_t(src[k]));
          first = false;
        }
        i = j + 1;
      }
      g_triMode = GL_TRIANGLE_STRIP;
      return true;
    }
    case 13: for (size_t i = 0; i + 3 < src.size(); i += 4) { add(src[i], src[i + 1], src[i + 2]); add(src[i], src[i + 2], src[i + 3]); } return true;
    case 8: for (size_t i = 0; i + 2 < src.size(); i += 3) { add(src[i], src[i + 1], src[i + 2]); /* rect list: 4º vértice implícito */ } return true;
    default: return false;
  }
}

// ---------------------------------------------------------------- fila de quadro
enum class Kind : uint8_t { Draw, Resolve, Skip };
struct Cmd {
  Kind kind;
  const GuestShader* vs = nullptr;
  const GuestShader* ps = nullptr;
  const char* skipReason = nullptr;
  size_t state = 0, indices = SIZE_MAX, fetch = SIZE_MAX;
  size_t inputs[kMaxInputs] = {};
  buffers::Ref vertexData[kMaxInputs], indexData;
  uint64_t indexAddress = 0;
  size_t streamInputs[kMaxInputs]{}, streamIndices = 0;
  uint32_t residentInputs = 0;
  bool residentIndices = false;
  uint32_t inputCount = 0, vertexCount = 0, indexCount = 0;
  uint32_t flags = 0, argb = 0;
  float clearDepth = 1.0f;
  int32_t rect[4] = {};
  bool hasRect = false;
  bool up = false;  // BeginVertices (2D/UI); falso = DrawVertices/DrawIndexedVertices
  int skinJob = -1;  // índice em Frame::skinJobs (skinning na CPU iniciado na captura)
  int pal = -1;      // índice em Frame::pals (paleta de ossos copiada na gravação)
  bool omitGroundMist = false;
  uint8_t level = 0;  // Resolve: nível de mip do destino
  uint8_t prim = 0;         // primitiva Xenos original (perfil)
  GLenum mode = GL_TRIANGLES;  // tiras da Xenos viram GL_TRIANGLE_STRIP (reinício = triângulos degenerados): 1/3 dos índices
};
struct SkinJob;
// Sem zerar no resize: o estado por desenho reserva 12,6 KB e só a parte lida na reprodução é escrita.
template<class T> struct RawAlloc : std::allocator<T> {
  template<class U> struct rebind { using other = RawAlloc<U>; };
  template<class U> void construct(U* q) noexcept { ::new (static_cast<void*>(q)) U; }
  template<class U, class... A> void construct(U* q, A&&... a) { ::new (static_cast<void*>(q)) U(std::forward<A>(a)...); }
};
using Blob = std::vector<uint8_t, RawAlloc<uint8_t>>;
// Paleta de ossos (textura float4 lida pelo VS) copiada quando o desenho é gravado. Lida da memória do jogo só na hora
// do desenho, o jogo já podia ter escrito a pose do quadro seguinte: corpo de um quadro com câmera de outro (tremor).
struct PalSnap { uint32_t base = 0, bytes = 0; size_t at = 0; uint64_t recHash = 0, endHash = 0; bool seen = false; };
struct Frame {
  Blob blob;
  std::vector<PalSnap> pals;
  std::vector<Cmd> cmds;
  std::vector<std::shared_ptr<SkinJob>> skinJobs;  // jobs do skinning deste quadro (donos compartilhados com o pool)
  uint32_t presentInterval = 1;
  Clock::time_point queuedAt{};
  double producerMs = 0, queueWaitMs = 0;
  size_t bufferBytes = 0; // conservative accounting, including references shared by draws
  void Clear() { blob.clear(); pals.clear(); cmds.clear(); skinJobs.clear(); bufferBytes = 0; }
};
int PalSnapMode() {  // 1 = copia na gravação, 2 = copia no fim do quadro, 0 = lê na hora do desenho (antigo)
  static const int m = [] { const char* e = std::getenv("NIER_PAL_SNAP"); return e ? std::atoi(e) : 1; }();
  return m;
}
bool PalProbe() { static const bool on = std::getenv("NIER_PAL_PROBE") != nullptr; return on; }
uint64_t PalHash(const uint8_t* p, size_t n) {
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); h = (h ^ w) * 1099511628211ull; }
  return h;
}
std::atomic<uint64_t> g_palTotal{0}, g_palEnd{0}, g_palReplay{0};
size_t Append(Frame& f, const void* p, size_t n) {
  size_t at = (f.blob.size() + 15) & ~size_t(15);
  if (p && n) {
    f.blob.resize(at);
    const auto* bytes = static_cast<const uint8_t*>(p);
    f.blob.insert(f.blob.end(), bytes, bytes + n);
  } else {
    f.blob.resize(at + n);
  }
  return at;
}

// Estado do device para um desenho: só o que a reprodução lê (fetch, constantes usadas pelos shaders, booleanas,
// registradores de alvo/mistura e o índice atual). Antes eram 12,6 KB por desenho, ~5 MB por quadro na vila.
size_t AppendDrawState(Frame& f, const uint8_t* state, const GuestShader* vs, const GuestShader* ps) {
  static const bool full = std::getenv("NIER_FULL_STATE") != nullptr || std::getenv("NIER_FRAME_DUMP") != nullptr;
  if (full) return Append(f, state, kStateSize);
  auto end = [](const GuestShader* s) {
    if (s->constEnd < 0) {
      const size_t lit = 256 - std::min<size_t>(256, s->literals.size() / 4); int e = 0;
      for (uint16_t r : s->constMap) if (r < lit) e = std::max(e, int(r) + 1);
      if (s->relativeConstants) e = 256;
      s->constEnd = e;
    }
    return uint32_t(s->constEnd) * 16;
  };
  const size_t at = (f.blob.size() + 15) & ~size_t(15);
  f.blob.resize(at + kStateSize);
  uint8_t* d = f.blob.data() + at;
  auto copy = [&](uint32_t off, uint32_t n) { std::memcpy(d + (off - kStateBegin), state + (off - kStateBegin), n); };
  copy(kFetchConstants, kVertexConstants - kFetchConstants);
  copy(kVertexConstants, end(vs));
  copy(kPixelConstants, end(ps));
  copy(kBoolConstants, 32);
  copy(kSurfaceInfo, 0x2950 - kSurfaceInfo);
  copy(kIndexBuffer, 4);
  return at;
}
Frame g_building, g_inflight;
std::mutex g_queueMutex;
std::condition_variable g_queueCv;
bool g_hasQueuedFrame = false, g_renderingFrame = false, g_quit = false;
std::thread g_thread;
std::atomic<uint32_t> g_interval{1};
std::atomic<uint64_t> g_frames{0}, g_draws{0}, g_skipped{0}, g_recordedBytes{0};
std::atomic<double> g_lastFrameMs{0};
std::vector<uint32_t> g_srcIndices;
std::vector<uint16_t> g_triIndices;
buffers::Cache g_bufferSnapshots;
uint64_t g_bufferRecordingFrame = 0; // recording thread, distinct Present boundaries
std::atomic<bool> g_vertexHalf{false};
bool ReferenceBuffers() { static bool value = std::getenv("NIER_BUFFER_REFERENCE") != nullptr; return value; }


// Teto do quadro em construção: se o jogo desenha muito sem Present (ex.: tela de carregamento), o quadro
// pendente é descartado em vez de crescer sem limite (cada realocação copiaria centenas de MB).
std::atomic<uint64_t> g_droppedFrames{0};
void GuardBuilding() {
  if (g_building.blob.size() + g_building.bufferBytes < (192u << 20) && g_building.cmds.size() < 100000) return;
  if (g_droppedFrames.fetch_add(1) < 5)
    std::fprintf(stderr, "[nier-gl] quadro sem Present descartado: %zu comandos, %zu MB\n", g_building.cmds.size(), g_building.blob.size() >> 20);
  g_building.Clear();
}

void RecordSkip(const char* reason) {
  Cmd c{Kind::Skip};
  c.skipReason = reason;
  g_building.cmds.push_back(std::move(c));
}

// Effect passes may load ALU constants from GPU memory without updating the
// device's shadow registers. Preserve those values only in recorded draw states.
struct MaterialConstants {
  std::array<std::array<uint8_t, 16>, 512> values;
  std::bitset<512> present;
  std::vector<uint16_t> touched;
};
std::mutex g_materialMutex;
std::unordered_map<uint32_t, MaterialConstants> g_materialConstants;

void ApplyMaterialConstants(uint32_t device, uint8_t* state) {
  std::lock_guard lock(g_materialMutex);
  auto it = g_materialConstants.find(device);
  if (it == g_materialConstants.end()) return;
  auto& material = it->second;
  uint8_t* bank = state + (kVertexConstants - kStateBegin);
  static_assert(kPixelConstants == kVertexConstants + 256 * 16);
  for (uint16_t index : material.touched)
    std::memcpy(bank + index * 16, material.values[index].data(), 16);
}

// ---------------------------------------------------------------- GL (thread de render)
struct TargetClear {
  uint32_t flags, argb;
  float depth;
  bool hasRect;
  std::array<int32_t, 4> rect;
};
struct Target {
  GLuint texture = 0, fbo = 0, depth = 0; int w = 0, h = 0; uint64_t clearedFrame = ~0ull; uint64_t drew3DFrame = ~0ull; bool from3D = false;
  // Resolve sem cópia (C1-G0): depois de um Resolve de tela cheia a textura do alvo passa ao destino (troca de
  // texturas entre FBOs, ping-pong) e `holder` guarda a chave em g_resolved onde está o conteúdo mais recente;
  // um desenho novo no alvo zera `holder`. Passes menores (bloom) desenham direto no FBO do destino.
  uint64_t holder = 0;
  uint64_t gameClearFrame = ~0ull;  // quadro do último ClearF de cor do jogo neste alvo (conteúdo válido sem 3D)
  // limpeza do jogo pendente: aplicada só quando o alvo é usado (desenho, Resolve, passe direto); alvo nunca usado no
  // quadro (sombra pulada, desenhos redirecionados) não ganha passe vazio na GPU
  std::vector<TargetClear> pendingClears;
  bool holderColorOnly = false;  // a troca levou só a cor: a profundidade da cena continua neste alvo
  // Resolve repetido da mesma tela para um 2º destino: este destino aponta para o outro só neste quadro
  // (sharedFrom/sharedFrame); mantém os próprios recursos (nada recriado por quadro na Mali).
  uint64_t sharedFrom = 0, sharedFrame = ~0ull;
  uint64_t lastCopy = 0;  // destino que já recebeu cópia deste conteúdo (Resolve repetido referencia, não copia)
  uint64_t whiteFrame = ~0ull;  // quadro em que foi limpo em branco (recepção de sombra pulada)
};
std::map<uint64_t, Target> g_targets;
std::map<uint64_t, Target> g_resolved;
uint64_t g_mainTarget = 0;
// Resolve preguiçoso (Mali: cada glCopyTexSubImage esvazia o tile e custa ms): a cópia só acontece se a
// textura destino for amostrada ou antes de o alvo de origem ser alterado; sem uso no quadro, é descartada.
GLuint g_blitProgram = 0, g_blitBuffer = 0, g_vertexBuffer = 0, g_indexBuffer = 0;
GLint g_blitRect = -1, g_blitFlip = -1;
bool DiagOsso() { static bool on = std::getenv("NIER_DIAG_OSSO") != nullptr; return on; }  // [nier-osso]/[nier-dyn] só com NIER_DIAG_OSSO=1
bool CaptureProfile() { static const bool on = std::getenv("NIER_CAPTURE_PROFILE") != nullptr; return on; }
bool GlProfile() { static bool on = std::getenv("NIER_GL_PROFILE") != nullptr; return on; }
// Cache de estado GL na CPU (como o glCache do Rayman): nenhum glGet e nenhuma chamada redundante no quadro.
// Quem muda estado fora deste cache (CreateTarget, blit, apresentação) chama InvalidateGl().
struct GlCache {
  GLuint fbo = ~0u, program = ~0u;
  GLuint tex[16]; int unit = -1;
  bool fixedValid = false;
  GLint vp[4] = {}; float dr[2] = {}; uint32_t blend = 0, depth = 0, mode = 0, mask = 0;
  uint32_t attribs = ~0u;  // bits dos atributos ligados (~0 = desconhecido)
  GlCache() { for (auto& t : tex) t = ~0u; }
};
GlCache g_gl;
GLint g_vsUniformVectors = 256;  // medido no init (Mali-450: 256)
void InvalidateGl() { g_gl = GlCache{}; }
// Medição do "desenho" (CPU dentro de glDrawElements no driver Mali): o que cada janela enviou
uint64_t g_vec4Sent = 0, g_vtVec4Sent = 0, g_indicesDrawn = 0, g_programsLinked = 0, g_programSwitches = 0;
uint64_t g_idxByClass[5] = {}, g_drawsByClass[5] = {}, g_skippedPrepass = 0, g_skippedShadow = 0, g_skippedReceive = 0;
bool g_mali = false;
struct TopDraw { uint32_t indices, vertices; uint8_t prim, cls; uint32_t vs, ps; int vsOps; };
std::vector<TopDraw> g_topDraws;  // só no perfil: desenhos da janela, para o top 10 por índices
uint8_t g_drawClassCurrent = 0;
uint64_t g_culledDraws = 0, g_culledIndices = 0, g_cullEval = 0, g_cullNoPattern = 0, g_cullNoData = 0;
bool g_shadowHold = false;  // quadro que reaproveita o mapa/máscara de sombra do anterior (NIER_SHADOW_RATE)
uint64_t g_shadowDrawn = ~0ull;  // último quadro em que a sombra foi desenhada
uint32_t g_shadowDraws = 0;
std::set<uint64_t> g_shadowMasks;
bool g_skipPrepass = false, g_skipShadow = false, g_sortByProgram = false;
uint32_t g_fboBinds = 0;  // por janela de perfil (troca de alvo = recarga/gravação de tiles na Mali)
void BindFbo(GLuint id) { if (g_gl.fbo != id) { g_gl.fbo = id; ++g_fboBinds; glBindFramebuffer(GL_FRAMEBUFFER, id); } }
// GL_EXT_discard_framebuffer: ao fechar um passe, a profundidade/estêncil não precisa voltar para a memória.
PFNGLDISCARDFRAMEBUFFEREXTPROC g_discard = nullptr;
PFNGLDISCARDFRAMEBUFFEREXTPROC g_discardColor = nullptr;  // só no Vulkan (nxgl): cor do alvo sem valor antes de um passe que regrava tudo
std::set<GLuint> g_depthKeep;  // texturas de profundidade com alias neste quadro (não descartar)
uint32_t g_discards = 0;
void DiscardDepth(GLuint fbo, GLuint depth) {
  if (!g_discard || !fbo || !depth || g_depthKeep.count(depth)) return;
  BindFbo(fbo);
  static const GLenum att[] = {GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT};
  g_discard(GL_FRAMEBUFFER, 2, att);
  ++g_discards;
}
void UseProgram(GLuint id) { if (g_gl.program != id) { g_gl.program = id; ++g_programSwitches; glUseProgram(id); } }
void ActiveUnit(int unit) { if (g_gl.unit != unit) { g_gl.unit = unit; glActiveTexture(GL_TEXTURE0 + unit); } }
void BindTexture(int unit, GLuint id) { if (g_gl.tex[unit] != id) { ActiveUnit(unit); g_gl.tex[unit] = id; glBindTexture(GL_TEXTURE_2D, id); } }
void SetAttribs(uint32_t count) {
  uint32_t want = count >= 32 ? ~0u : (1u << count) - 1;
  if (g_gl.attribs == want) return;
  for (uint32_t i = 0; i < kMaxInputs; ++i) {
    bool on = (want >> i) & 1, was = g_gl.attribs != ~0u && ((g_gl.attribs >> i) & 1);
    if (g_gl.attribs == ~0u || on != was) { if (on) glEnableVertexAttribArray(i); else glDisableVertexAttribArray(i); }
  }
  g_gl.attribs = want;
}
struct PendingCopy { uint64_t src, dst; int x0, y0, w, h; bool srcResolved; };
std::vector<PendingCopy> g_pendingCopies;
std::set<uint64_t> g_frameSampled, g_everSampled;
uint32_t g_copiesDone = 0, g_copiesSkipped = 0;
// Cópia parcial de Resolve = quad com a textura de origem desenhado no FBO do destino (blit pela GPU, como o
// Rayman no mesmo .164). Sem glGet (no Mali sincroniza o pipeline) e sem glCopyTexSubImage (grava e relê a
// tela). O desenho seguinte religa FBO/programa/estado por conta própria (ReplayDraw/CurrentTarget).
void DoCopy(const PendingCopy& p) {
  auto& srcMap = p.srcResolved ? g_resolved : g_targets;
  auto s = srcMap.find(p.src); auto d = g_resolved.find(p.dst);
  if (s == srcMap.end() || d == g_resolved.end() || !s->second.texture || !d->second.fbo) return;
  Target& src = s->second; Target& dst = d->second;
  BindFbo(dst.fbo);
  glViewport(0, 0, dst.w, dst.h);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
  glDepthMask(GL_FALSE);
  glColorMask(1, 1, 1, 1);
  g_gl.fixedValid = false;
  UseProgram(g_blitProgram);
  BindTexture(0, src.texture);
  glUniform4f(g_blitRect, float(p.w) / src.w, float(p.h) / src.h, float(p.x0) / src.w, float(p.y0) / src.h);
  glUniform1f(g_blitFlip, 0.0f);
  glBindBuffer(GL_ARRAY_BUFFER, g_blitBuffer);
  SetAttribs(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  dst.from3D = src.drew3DFrame == g_frames.load() || src.gameClearFrame == g_frames.load();
  ++g_copiesDone;
  if (GlProfile()) { static int n = 0; if (n++ < 12) std::fprintf(stderr, "[nier-perfil] cópia parcial: origem %dx%d%s janela %d,%d %dx%d -> destino %dx%d (chave %016llX)\n", src.w, src.h, p.srcResolved ? " (resolvida)" : "", p.x0, p.y0, p.w, p.h, dst.w, dst.h, (unsigned long long)p.dst); }
}
uint32_t g_aliases = 0, g_directDraws = 0, g_directPasses = 0;
void FlushCopiesFrom(uint64_t src) {  // antes de alterar o alvo de origem
  for (size_t i = 0; i < g_pendingCopies.size();) {
    if (g_pendingCopies[i].src == src) { DoCopy(g_pendingCopies[i]); g_pendingCopies.erase(g_pendingCopies.begin() + i); }
    else ++i;
  }
}
void FlushCopyTo(uint64_t dst) {  // antes de amostrar a textura destino
  for (size_t i = 0; i < g_pendingCopies.size(); ++i)
    if (g_pendingCopies[i].dst == dst) { DoCopy(g_pendingCopies[i]); g_pendingCopies.erase(g_pendingCopies.begin() + i); return; }
}
std::map<std::string, uint32_t> g_skipReasons;
bool g_depth24 = false;
// Profundidade como textura (GL_OES_depth_texture): o Resolve de profundidade do jogo (flags & 4) vira alias da
// textura de profundidade do alvo, amostrada pelos PS de formato 22 (nuvens/partículas suaves, sombra). Sem a
// extensão, branco (sem sombra) como antes.
bool g_depthTexture = false;
std::map<uint64_t, GLuint> g_depthAlias;  // chave da textura fmt 22 -> textura de profundidade GL

void Skip(const char* reason) {
  ++g_skipped;
  if (++g_skipReasons[reason] == 1) std::fprintf(stderr, "[nier-gl] desenho pulado: %s\n", reason);
}

bool MaterialAudit() {
  static const bool enabled = [] {
    const char* value = std::getenv("NIER_MATERIAL_AUDIT");
    return value && std::strcmp(value, "1") == 0;
  }();
  return enabled;
}

void AuditShaderFailure(const GuestShader* shader, const char* stage) {
  if (shader && shader->ok) return;
  static thread_local std::set<std::pair<std::string_view, uint64_t>> seen;
  const uint64_t key = shader ? shader->key : 0;
  if (seen.emplace(stage, key).second)
    std::fprintf(stderr, "[nier-material] tradução %s quadro=%llu chave=%016llx motivo=%.160s\n",
                 stage, static_cast<unsigned long long>(g_frames.load()), static_cast<unsigned long long>(key),
                 shader ? shader->error.c_str() : "sem fetch de shader");
}

GLuint StartShader(GLenum type, const char* source) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &source, nullptr);
  glCompileShader(s);  // LEVE_OK: compilar só na 1ª vez do programa (cache g_programs por chave VS/PS) e no init do blit
  return s;
}

GLuint CompileShader(GLenum type, const char* source, const char* name) {
  const GLuint s = StartShader(type, source);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096]; glGetShaderInfoLog(s, sizeof log, nullptr, log);
    std::fprintf(stderr, "[nier-gl] compilação %s falhou: %s\n", name, log);
    glDeleteShader(s); return 0;
  }
  return s;
}

void CreateBlit() {
  // r = (escala.xy, deslocamento.xy) da janela de origem em UV; flip = 1 desvira (apresentação), 0 copia reto (Resolve).
  // uma declaração por linha (o conversor GLES2->Vulkan do nxgl lê linha a linha)
  const char* vs = "attribute vec2 p;\nvarying vec2 uv;\nuniform vec4 r;\nuniform mediump float flip;\nvoid main(){ vec2 q = p * 0.5 + 0.5; q.y = mix(q.y, 1.0 - q.y, flip); uv = q * r.xy + r.zw; gl_Position = vec4(p, 0.0, 1.0); }\n";
  // Resolve preserves HDR metadata in alpha. Only presentation (flip=1) is opaque.
  const char* fs = "precision mediump float;\nvarying vec2 uv;\nuniform sampler2D t;\nuniform mediump float flip;\nvoid main(){ gl_FragColor = texture2D(t, uv); gl_FragColor.a = mix(gl_FragColor.a, 1.0, flip); }\n";
  GLuint v = CompileShader(GL_VERTEX_SHADER, vs, "blit"), f = CompileShader(GL_FRAGMENT_SHADER, fs, "blit");
  g_blitProgram = glCreateProgram();
  glAttachShader(g_blitProgram, v); glAttachShader(g_blitProgram, f);
  glBindAttribLocation(g_blitProgram, 0, "p");
  glLinkProgram(g_blitProgram);  // LEVE_OK: inicialização (CreateBlit, uma vez)
  glDeleteShader(v); glDeleteShader(f);
  g_blitRect = glGetUniformLocation(g_blitProgram, "r");
  g_blitFlip = glGetUniformLocation(g_blitProgram, "flip");
  const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  glGenBuffers(1, &g_blitBuffer);
  glBindBuffer(GL_ARRAY_BUFFER, g_blitBuffer);
  glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
  glGenBuffers(1, &g_vertexBuffer);
  glGenBuffers(1, &g_indexBuffer);
  const char* ext = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  g_depth24 = ext && std::strstr(ext, "GL_OES_depth24");
  g_depthTexture = ext && std::strstr(ext, "GL_OES_depth_texture") && !std::getenv("NIER_NO_DEPTH_TEXTURE");
  if (ext && std::strstr(ext, "GL_EXT_discard_framebuffer") && !std::getenv("NIER_NO_DISCARD"))
    g_discard = reinterpret_cast<PFNGLDISCARDFRAMEBUFFEREXTPROC>(eglGetProcAddress("glDiscardFramebufferEXT"));  // LEVE_OK: inicialização
  std::fprintf(stderr, "[nier-gl] profundidade: depth24 %d, textura de profundidade %d, discard %d\n", int(g_depth24), int(g_depthTexture), int(g_discard != nullptr));
}

void ReleaseTarget(Target& t) {
  if (t.texture) glDeleteTextures(1, &t.texture);
  if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
  if (t.depth) { if (g_depthTexture) glDeleteTextures(1, &t.depth); else glDeleteRenderbuffers(1, &t.depth); }
  t = Target{};
}
uint32_t g_targetCreates = 0;  // alvos (re)criados na janela: na Mali cada criação custa ms
void CreateTarget(Target& t, int w, int h, bool withDepth) {
  ++g_targetCreates;
  auto pending = std::move(t.pendingClears);
  const auto gameClearFrame = t.gameClearFrame;
  ReleaseTarget(t);
  t.pendingClears = std::move(pending);
  t.gameClearFrame = gameClearFrame;
  InvalidateGl();  // liga textura/FBO/renderbuffer fora do cache
  t.w = w; t.h = h;
  glGenTextures(1, &t.texture);
  glBindTexture(GL_TEXTURE_2D, t.texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glGenFramebuffers(1, &t.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
  static bool reportedStorage = false;
  if (!reportedStorage) {
    reportedStorage = true;
    GLint bits[4]{};
    glGetIntegerv(GL_RED_BITS, &bits[0]); // LEVE_OK: actual RGBA texture storage, once at first target creation
    glGetIntegerv(GL_GREEN_BITS, &bits[1]); // LEVE_OK: actual RGBA texture storage, once at first target creation
    glGetIntegerv(GL_BLUE_BITS, &bits[2]); // LEVE_OK: actual RGBA texture storage, once at first target creation
    glGetIntegerv(GL_ALPHA_BITS, &bits[3]); // LEVE_OK: actual RGBA texture storage, once at first target creation
    std::fprintf(stderr, "[nier-gl] alvo RGBA/UNSIGNED_BYTE: bits efetivos %d/%d/%d/%d%s\n", bits[0], bits[1], bits[2], bits[3],
                 bits[0]>=8 && bits[1]>=8 && bits[2]>=8 && bits[3]>=8 ? "" : " INSUFICIENTES para HDR alpha");
  }
  if (withDepth && g_depthTexture) {
    glGenTextures(1, &t.depth);
    glBindTexture(GL_TEXTURE_2D, t.depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, w, h, 0, GL_DEPTH_COMPONENT, g_depth24 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.depth, 0);
  } else if (withDepth) {
    glGenRenderbuffers(1, &t.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
    glRenderbufferStorage(GL_RENDERBUFFER, g_depth24 ? GL_DEPTH_COMPONENT24_OES : GL_DEPTH_COMPONENT16, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
  }
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) std::fprintf(stderr, "[nier-gl] FBO incompleto %dx%d\n", w, h);
  glDepthMask(GL_TRUE);
  glClearColor(0, 0, 0, 1);
  glClearDepthf(1.0f);
  glClear(GL_COLOR_BUFFER_BIT | (withDepth ? GL_DEPTH_BUFFER_BIT : 0));
}

float Scale() { return float(g_config.renderWidth) / 1280.0f; }
// Chave de textura por endereço físico (o objeto pode trazer bits altos de mapeamento, ex. 0xF105…).
// Endereço ≥ 0xE0000000 (heap física de 4 KB) corresponde a físico + 0x1000 (o mesmo do index buffer).
uint64_t TexKey(const xenos::TextureFetch& t) { return uint64_t(PhysicalOf(t.base)) << 32 | uint64_t(t.width) << 16 | t.height; }

// Alvo de cor atual do guest (chave RB_SURFACE_INFO/RB_COLOR_INFO), na resolução interna.
// Limpeza única por quadro de um alvo (cor e profundidade), com o FBO já ligado.
void ClearOncePerFrame(Target& t) {
  if (t.clearedFrame == g_frames.load()) return;
  t.clearedFrame = g_frames.load();
  glDisable(GL_SCISSOR_TEST);
  glDepthMask(GL_TRUE);
  glColorMask(1, 1, 1, 1);
  glClearDepthf(1.0f);
  glClearColor(0, 0, 0, 1);
  glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
  g_gl.fixedValid = false;
}
// FBO próprio do destino de Resolve (passe desenhado direto, sem cópia): tamanho do destino na escala interna.
Target& DirectTarget(uint64_t key, int w, int h) {
  Target& t = g_resolved[key];
  if (t.w != w || t.h != h || !t.depth) CreateTarget(t, w, h, true);
  t.sharedFrom = 0;
  BindFbo(t.fbo);
  ClearOncePerFrame(t);
  return t;
}
void ApplyPendingClear(Target& t, GLuint fbo, int w, int h, float extraScale = 1.0f) {
  if (t.pendingClears.empty()) return;
  const float s = Scale() * extraScale;
  BindFbo(fbo);
  g_gl.fixedValid = false;
  glColorMask(1, 1, 1, 1);
  glDepthMask(GL_TRUE);
  for (const auto& clear : t.pendingClears) {
    if (clear.hasRect) {
      const int x0 = std::clamp(int(std::floor(clear.rect[0] * s)), 0, w);
      const int y0 = std::clamp(int(std::floor(clear.rect[1] * s)), 0, h);
      const int x1 = std::clamp(int(std::ceil(clear.rect[2] * s)), 0, w);
      const int y1 = std::clamp(int(std::ceil(clear.rect[3] * s)), 0, h);
      glEnable(GL_SCISSOR_TEST);
      glScissor(x0, h - y1, std::max(0, x1 - x0), std::max(0, y1 - y0));
    } else {
      glDisable(GL_SCISSOR_TEST);
    }
    if (clear.flags & 0x100) {
      const uint32_t argb = clear.argb;
      glClearColor(((argb >> 16) & 255) / 255.f, ((argb >> 8) & 255) / 255.f,
                   (argb & 255) / 255.f, (argb >> 24) / 255.f);
    }
    if (clear.flags & 0x200) glClearDepthf(clear.depth);
    glClear(((clear.flags & 0x100) ? GL_COLOR_BUFFER_BIT : 0) |
            ((clear.flags & 0x200) ? GL_DEPTH_BUFFER_BIT : 0));
  }
  glDisable(GL_SCISSOR_TEST);
  t.pendingClears.clear();
}
uint64_t TargetKeyOf(const uint8_t* state);
Target& CurrentTarget(const uint8_t* state, bool forDraw = true) {
  uint32_t surface = BE32(Field(state, kSurfaceInfo)), color = BE32(Field(state, kColorInfo));
  uint64_t key = uint64_t(color & 0xF0FFF) << 16 | (surface & 0x3FFF);
  uint32_t guestPitch = std::max<uint32_t>(surface & 0x3FFF, 1);
  // altura: 720 do guest, ou o que o viewport pedir (mapa de sombra 1024x1024 desenha até y = 1024)
  float vpBottom = BEF(Field(state, kViewport + 12)) + std::fabs(BEF(Field(state, kViewport + 8)));
  int guestH = std::clamp(int(std::lround(vpBottom)), 720, 2048);
  int w = std::max(1, int(guestPitch * Scale() + 0.5f)), h = std::max(1, int(guestH * Scale() + 0.5f));
  if (!g_pendingCopies.empty()) FlushCopiesFrom(key);
  Target& t = g_targets[key];
  if (t.w != w || (forDraw ? t.h < h : t.h != h && t.h < h)) CreateTarget(t, w, std::max(h, t.h), true);
  if (forDraw) { t.holder = 0; t.holderColorOnly = false; t.lastCopy = 0; }  // o conteúdo mais novo volta a ser a textura do próprio alvo
  if ((key & 0x3FFF) > (g_mainTarget & 0x3FFF)) g_mainTarget = key;
  BindFbo(t.fbo);
  // O ClearF do 9328 ainda não foi localizado e os Resolve do jogo não pedem limpeza (flags 0/4):
  // cor e profundidade são limpas na 1ª vez do alvo em cada quadro (sem isso, passes aditivos que
  // realimentam a tela resolvida saturam para branco).
  ClearOncePerFrame(t);
  ApplyPendingClear(t, t.fbo, t.w, t.h);
  return t;
}

// ---- texturas
// Conferência de mudança com recuo (regime ≤ 1 ms/quadro na Mali): textura que não muda é conferida a cada
// 2, 4, … 64 quadros; a que já mudou alguma vez, no máximo a cada 8 (texto novo aparece em < 0,3 s a 30 fps);
// a que muda sempre (planos de vídeo) volta a ser conferida todo quadro.
struct Texture { std::array<float,4> hdrGain{},hdrBias{}; GLuint id = 0; uint64_t signature = 0; uint32_t uploads = 0; uint64_t lastUsed = 0, checkedFrame = ~0ull, capturedFrame = ~0ull; GLenum glFormat = 0; uint64_t nextCheck = 0; uint32_t stable = 0, bytes = 0; bool linearRgb = false; };
struct GuestTextureKey {
  uint64_t surface, layout; uint32_t mip;
  bool operator==(const GuestTextureKey&) const = default;
};
struct GuestTextureHash {
  size_t operator()(const GuestTextureKey& key) const {
    return std::hash<uint64_t>{}(key.surface ^ (key.layout * 0x9e3779b97f4a7c15ull) ^ (uint64_t(key.mip) << 7));
  }
};
GuestTextureKey GuestTextureView(const xenos::TextureFetch& t, bool linear, uint8_t filters = 255) {
  const uint64_t layout = t.format | (uint64_t(t.swizzle) << 6) | (uint64_t(t.endian) << 18) |
      (uint64_t(t.pitch) << 20) | (uint64_t(t.packedMips) << 35) | (uint64_t(t.tiled) << 36) |
      (uint64_t(t.clampX) << 37) | (uint64_t(t.clampY) << 40) | (uint64_t(linear) << 43) | (uint64_t(filters) << 44);
  return {TexKey(t), layout | (uint64_t(t.maxMip) << 52), filters != 255 ? t.mipBase : 0};
}
std::unordered_map<GuestTextureKey, Texture, GuestTextureHash> g_textures;
std::vector<uint8_t> g_pixels;
GLuint g_white = 0;

// Only guest-backed textures can be reconstructed here. Render targets keep their own lifetime.
void TrimGuestTextures(uint64_t frame) {
  if (frame % 60 != 0) return;
  std::vector<IdleTexture> idle;
  std::vector<GuestTextureKey> keys;
  idle.reserve(g_textures.size()); keys.reserve(g_textures.size());
  for (const auto& [key, t] : g_textures) {
    idle.push_back({t.lastUsed, t.bytes, keys.size()});
    keys.push_back(key);
  }
  size_t removed = 0;
  for (size_t i : TexturesToDrop(std::move(idle), frame, IdleTextureBudget())) {
    auto it = g_textures.find(keys[i]);
    if (it->second.id) glDeleteTextures(1, &it->second.id);
    g_textures.erase(it);
    ++removed;
  }
  if (removed) std::fprintf(stderr, "[nier-texturas] descartadas %zu, restantes %zu\n", removed, g_textures.size());
}

// Conteúdo inteiro até 2 MB (atlas de fonte e texturas escritas pela CPU mudam em poucos bytes);
// acima disso, 64 amostras. Pendente para a Mali: trocar por write watch da memória física (ReXGlue).
uint64_t Signature(uint32_t base, uint32_t span, bool sampled = false) {
  uint64_t h = 1469598103934665603ull ^ span;
  if (!sampled && span <= (2u << 20)) {
    if (const uint8_t* p = Physical(base, span)) {
      size_t words = span / 8;
      for (size_t i = 0; i < words; ++i) { uint64_t w; std::memcpy(&w, p + 8 * i, 8); h = (h ^ w) * 0x100000001B3ull; h ^= h >> 29; }
      return h;
    }
  }
  for (uint32_t i = 0; i < 64; ++i) {
    uint32_t off = span > 8 ? uint32_t(uint64_t(span - 8) * i / 63) : 0;
    uint64_t w = 0;
    if (const uint8_t* p = Physical(base + off, 8)) std::memcpy(&w, p, 8);
    h = (h ^ w) * 1099511628211ull;
  }
  return h;
}

GLuint White() {
  if (!g_white) {
    uint32_t px = 0xFFFFFFFF;
    glGenTextures(1, &g_white);
    glBindTexture(GL_TEXTURE_2D, g_white);
    g_gl.tex[std::max(g_gl.unit, 0)] = g_white;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  return g_white;
}

double g_pResolve = 0; uint32_t g_resolves = 0, g_resolveCopies = 0;
double g_pTarget = 0, g_pState = 0, g_pBuffers = 0, g_pDraw = 0, g_pFinish = 0;
double Ms(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
inline uint64_t ThreadCpuNs() { timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec); }
double StallThreshold() {
  static const double ms = [] {
    const char* value = std::getenv("NIER_STALL_MS");
    return value ? std::atof(value) : 0.0;
  }();
  return ms;
}
double g_textureMs = 0, g_sigMs = 0, g_decodeMs = 0, g_uploadMs = 0, g_replayMs = 0, g_swapMs = 0;
// C1-H2 frameskip na fila de replay (lógica do NieR é por Δt real: o jogo não pode esperar o GL).
// NIER_FRAMESKIP=auto: se a thread GL ainda não pegou o quadro anterior, o novo o substitui (o antigo é pulado) em
// vez de o jogo esperar; no máximo 3 pulos seguidos (stride ≤ 4). 2|3|4 = 1 desenhado a cada N, pulos espalhados.
// 1 = sem pulo. Pular é seguro para a lógica: o renderizador não devolve nada à memória do guest; alvos/Resolve
// ficam do último quadro desenhado.
std::atomic<bool> g_frameskipAuto{false};
// C1-I2: linha [nier-exposicao] sempre ligada (janela de log): PC0 de material, última cópia de volta, tarja (cor do vértice e texel)
float g_expPc0[3] = {0, 0, 0}; uint8_t g_expRb[4] = {0, 0, 0, 0}; uint32_t g_expRbLevel = 0, g_expRbAddr = 0, g_expRbCount = 0;
float g_barColor[4] = {0, 0, 0, 0}; uint8_t g_barTexel[4] = {0, 0, 0, 0}; uint32_t g_barFmt = 0, g_barCount = 0; bool g_barDecoded = false;
// C1-H7 NIER_AB_CYCLE=1: numa abertura só, a partir da 1ª cena 3D troca de modo a cada NIER_AB_PERIOD s (padrão 6) e
// registra o custo do quadro na thread GL por modo. Imagem errada de propósito (diagnóstico).
// 0 base, 1 sem pós/UP (cls 3), 2 sem cenário (cls 0), 3 sem Resolve, 4 PS chapado, 5 tesoura 1x1 (sem preenchimento)
int g_abMode = 0;
// 6 cenário sem glDrawElements (estado/uniformes/buffers continuam), 7 cenário com metade dos índices (mesma faixa de vértices),
// 8 LOD por distância (NIER_LOD_DIST ou 60)
const char* kAbNames[] = {"base", "sem-pos", "sem-cenario", "sem-resolve", "ps-chapado", "tesoura-1x1", "cenario-sem-glDraw", "cenario-metade-indices", "lod-distancia", "sem-agrupamento", "sem-personagens", "cenario-metade-desenhos", "texturas-1x1", "personagens-ps-chapado", "personagens-sem-discard", "personagens-tesoura", "personagens-sem-envio"};
std::atomic<uint64_t> g_fsUpdates{0}, g_fsDropped{0}, g_fsMaxBurst{0};
std::atomic<uint64_t> g_triHits{0}, g_triMisses{0}, g_recordNs{0}, g_recordCpuNs{0};  // perfil da thread de captura
std::atomic<uint64_t> g_recPhaseNs[7];  // RecordDraw por etapa: shaders, estado, índices, vértices, IB, skin, resto
std::atomic<uint64_t> g_gameWaitNs{0};  // tempo da thread de render em decodificação/envio de texturas (por janela de log)
GLuint TextureForImpl(const xenos::TextureFetch& t, bool allowResolved, bool requestLinear, bool& linear, uint8_t filters);
GLuint TextureFor(const xenos::TextureFetch& t, bool allowResolved = true, uint32_t gammaMask = 0,
                  uint8_t filters = 255, bool* whiteFallback = nullptr) {
  auto t0 = Clock::now();
  bool linear = false;
  GLuint id = TextureForImpl(t, allowResolved, gammaMask == 7, linear, filters);
  if (whiteFallback) *whiteFallback = id == g_white;
#ifdef NIER_RENDER_VULKAN
  if (gammaMask && !linear) {
    if (GLuint derived = nxgl::GammaTexture(id, gammaMask)) id = derived;
  }
#endif
  g_textureMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return id;
}
GLuint TextureForImpl(const xenos::TextureFetch& t, bool allowResolved, bool requestLinear, bool& linear, uint8_t filters) {
  uint64_t key = TexKey(t);
  static const bool abNoResolved = std::getenv("NIER_AB_UP_GUEST") != nullptr;  // A/B: UP lê sempre a memória
  if (auto r = g_resolved.find(key); r != g_resolved.end() && (allowResolved || r->second.from3D) && !(abNoResolved && !allowResolved)) {
    g_everSampled.insert(key);
    if (!g_pendingCopies.empty()) FlushCopyTo(key);
    if (r->second.sharedFrom && r->second.sharedFrame == g_frames.load())
      if (auto h = g_resolved.find(r->second.sharedFrom); h != g_resolved.end() && h->second.texture) return h->second.texture;
    return r->second.texture ? r->second.texture : White();
  }
  if (t.format == xenos::k248) {
    if (auto d = g_depthAlias.find(key); d != g_depthAlias.end()) return d->second;
    // Sem textura de profundidade: branco = "sem sombra" nos PS que comparam. Não é desenho pulado.
    static bool once = false;
    if (!once) { once = true; std::fprintf(stderr, "[nier-gl] textura de profundidade (fmt 22) %ux%u amostrada: branco (sem sombra)\n", t.width, t.height); }
    return White();
  }
  if (!xenos::Supported(t.format) || t.dimension != 1) {
    static std::map<uint32_t, uint32_t> seen;
    uint32_t k = t.format | t.dimension << 8;
    if (++seen[k] == 1) std::fprintf(stderr, "[nier-gl] textura sem suporte: formato %u dimensão %u (%ux%u)\n", t.format, t.dimension, t.width, t.height);
    Skip("formato/dimensão de textura não suportado (branco)"); return White();
  }
  static const bool useLinearRgb = std::getenv("NIER_LEGACY_GAMMA_CACHE") == nullptr;
  const bool direct = requestLinear && useLinearRgb && (t.format == xenos::kDXT1 || t.format == xenos::kDXT3 || t.format == xenos::kDXT5);
  Texture& tex = g_textures[GuestTextureView(t, direct, filters)];
  linear = tex.linearRgb;
  uint64_t frame = g_frames.load();
  tex.lastUsed = frame;
  const bool capture = t_recPages && tex.capturedFrame != frame;
  if (!capture && tex.id && (tex.checkedFrame == frame || frame < tex.nextCheck)) return tex.id;
  tex.checkedFrame = frame;
  uint32_t bpe = xenos::BytesPerElement(t.format);
  bool block = xenos::Block(t.format);
  uint32_t bw = block ? (t.width + 3) / 4 : t.width, bh = block ? (t.height + 3) / 4 : t.height;
  uint32_t pitchE = std::max(block ? t.pitch / 4 : t.pitch, bw);
  uint32_t span = ((pitchE + 31) & ~31u) * ((bh + 31) & ~31u) * bpe;
  if (t.tiled) span = std::max(4096u, span);  // tiled tail may use another bank in the same 4 KiB page
  // Record resident textures for replay without retiring and rebuilding the entire GPU cache.
  if (capture) {
    Physical(t.base, span);
    tex.capturedFrame = frame;
  }
  auto ts = Clock::now();
  // Planos de vídeo (k8 reenviado): o quadro novo muda tudo, 64 amostras bastam e poupam ~1,4 MB de leitura.
  uint64_t sig = Signature(t.base, span, t.format == xenos::k8 && tex.uploads >= 2);
  xenos::MipRegion mipRegions[13];
  static const bool authoredMips = std::getenv("NIER_GENERATED_MIPS") == nullptr;
  static const bool normalMips = !std::getenv("NIER_GENERATED_NORMAL_MIPS");
  unsigned mipCount = (authoredMips && (t.format != xenos::kCTX1 || normalMips) && g_config.mipmaps && filters < 64 && ((filters >> 4) & 3) != 2)
      ? xenos::SquareBcMips(t, mipRegions) : 0;
  if (t.format == xenos::kCTX1 && !g_replayPages.empty()) {
    for (unsigned i = 0; i < mipCount; ++i) {
      const auto& region = mipRegions[i];
      const uint64_t start = PhysicalOf(region.fetch.base), end = start + region.bytes;
      if (end > 0x20000000ull ||
          std::find(g_replayPages.begin() + (start >> 12),
                    g_replayPages.begin() + ((end + 4095) >> 12), false)
              != g_replayPages.begin() + ((end + 4095) >> 12)) {
        mipCount = 0;
        break;
      }
    }
  }
  uint32_t previous = 0;
  for (unsigned level = 0; level < mipCount; ++level) {
    const auto& region = mipRegions[level];
    if (level && region.fetch.base == previous) continue;  // a packed tail shares pages
    if (capture) Physical(region.fetch.base, region.bytes);
    sig = sig * 1099511628211ull ^ Signature(region.fetch.base, region.bytes);
    previous = region.fetch.base;
  }
  auto td = Clock::now();
  g_sigMs += std::chrono::duration<double, std::milli>(td - ts).count();
  if (tex.id && sig == tex.signature) {
    tex.stable = std::min<uint32_t>(tex.stable + 1, tex.uploads > 1 ? 3 : 6);
    tex.nextCheck = frame + (1ull << tex.stable);
    return tex.id;
  }
  tex.stable = 0; tex.nextCheck = frame + 1;
  if (t.format == xenos::k8) { static int n = 0; if (n++ < 4) std::fprintf(stderr, "[nier-k8] %ux%u swizzle %03X endian %u tiled %d\n", t.width, t.height, t.swizzle, t.endian, int(t.tiled)); }
  // k8 com swizzle identidade (planos de vídeo): caminho rápido direto para LUMINANCE_ALPHA.
  td = Clock::now();
  static std::vector<uint8_t> lumAlpha;
  bool lum = t.format == xenos::k8 && t.swizzle == 0xA00 && xenos::DecodeK8Luminance(Physical, t, lumAlpha);
  bool la = !lum && t.format == xenos::k8 && t.swizzle == 0x688 && xenos::DecodeK8LumAlpha(Physical, t, lumAlpha);
  if ((la || lum) && std::getenv("NIER_K8_CHECK")) {  // diagnóstico: compara com o decodificador genérico
    static int checks = 0;
    if (checks++ < 40 && xenos::DecodeLevel0(Physical, t, g_pixels)) {
      size_t bad = 0;
      for (size_t i = 0, n = size_t(t.width) * t.height; i < n; ++i) bad += lumAlpha[(lum ? 1 : 2) * i] != g_pixels[4 * i];
      std::fprintf(stderr, "[nier-k8] %ux%u diferenças %zu\n", t.width, t.height, bad);
    }
  }
  if(t.format==xenos::k16161616Expand) {
    std::vector<float> values;Hdr8Image planes;
    bool pot=(t.width&(t.width-1))==0&&(t.height&(t.height-1))==0;
    if(!ReadHdrHalf(Physical,t,values)||!PackHdr8(t.width,t.height,std::move(values),planes,g_config.mipmaps&&pot)) {Skip("HDR8 não representável");return tex.id?tex.id:White();}
    auto tu=Clock::now();g_decodeMs+=std::chrono::duration<double,std::milli>(tu-td).count();
    bool fresh=!tex.id;
    if(!tex.id)glGenTextures(1,&tex.id);
    ActiveUnit(std::max(g_gl.unit,0));glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    const GLint wrap[]={GL_REPEAT,GL_MIRRORED_REPEAT,GL_CLAMP_TO_EDGE};
    {glBindTexture(GL_TEXTURE_2D,tex.id);g_gl.tex[g_gl.unit]=tex.id;
      for(size_t level=0;level<planes.levels.size();++level){auto& mip=planes.levels[level];const auto& bytes=mip.pixels;
        if(fresh)glTexImage2D(GL_TEXTURE_2D,level,GL_RGBA,mip.width,mip.height,0,GL_RGBA,GL_UNSIGNED_BYTE,bytes.data());
        else glTexSubImage2D(GL_TEXTURE_2D,level,0,0,mip.width,mip.height,GL_RGBA,GL_UNSIGNED_BYTE,bytes.data());
      }
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,planes.levels.size()>1?GL_LINEAR_MIPMAP_NEAREST:GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,(pot||t.clampX>=2)?wrap[std::min(t.clampX,2u)]:GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,(pot||t.clampY>=2)?wrap[std::min(t.clampY,2u)]:GL_CLAMP_TO_EDGE);
    }
    tex.hdrGain=planes.gain;tex.hdrBias=planes.bias;tex.glFormat=GL_RGBA;++tex.uploads;tex.signature=sig;tex.bytes=uint32_t(size_t(t.width)*t.height*16/3);
    if(fresh)std::fprintf(stderr,"[nier-hdr8] %08X %ux%u gain %g %g %g %g bias %g %g %g %g mips%zu\n",t.base,t.width,t.height,planes.gain[0],planes.gain[1],planes.gain[2],planes.gain[3],planes.bias[0],planes.bias[1],planes.bias[2],planes.bias[3],planes.levels.size());
    g_uploadMs+=std::chrono::duration<double,std::milli>(Clock::now()-tu).count();return tex.id;
  }
  if (!la && !lum && !xenos::DecodeLevel0(Physical, t, g_pixels)) { Skip("decodificação de textura (branco)"); return tex.id ? tex.id : White(); }
  if (const char* dump = std::getenv("NIER_DUMP_TEXTURES"); dump && !la && !lum && tex.uploads < 3) {  // diagnóstico
    char name[160];
    std::snprintf(name, sizeof name, "%s/tex_%08X_%ux%u_f%u_u%u.ppm", dump, t.base, t.width, t.height, t.format, tex.uploads);
    if (FILE* f = std::fopen(name, "wb")) {
      std::fprintf(f, "P6\n%u %u\n255\n", t.width, t.height);
      for (size_t i = 0; i < size_t(t.width) * t.height; ++i) std::fwrite(&g_pixels[i * 4], 1, 3, f);
      std::fclose(f);
    }
    std::string alpha = std::string(name) + ".alfa.pgm";
    if (FILE* f = std::fopen(alpha.c_str(), "wb")) {
      std::fprintf(f, "P5\n%u %u\n255\n", t.width, t.height);
      for (size_t i = 0; i < size_t(t.width) * t.height; ++i) std::fwrite(&g_pixels[i * 4 + 3], 1, 1, f);
      std::fclose(f);
    }
  }
  auto tu = Clock::now();
  g_decodeMs += std::chrono::duration<double, std::milli>(tu - td).count();
  bool fresh = !tex.id;
  if (GlProfile()) {  // o que foi decodificado na janela: 1ª vez x redecodificação, por formato/tamanho
    static std::map<std::string, std::pair<uint32_t, double>> hist; static uint64_t lastFrame = 0; static uint32_t nFirst = 0, nRe = 0;
    static Clock::time_point lastTime = Clock::now();
    char k[48]; std::snprintf(k, sizeof k, "f%u %ux%u%s", t.format, t.width, t.height, fresh ? "" : " re");
    auto& e = hist[k]; ++e.first; e.second += std::chrono::duration<double, std::milli>(tu - td).count();
    if (fresh) ++nFirst; else ++nRe;
    if (frame >= lastFrame + 120 || Clock::now() - lastTime >= std::chrono::seconds(5)) {
      lastFrame = frame; lastTime = Clock::now();
      std::string line;
      std::vector<std::pair<double, std::string>> top;
      for (auto& [n, v] : hist) top.push_back({v.second, n + " x" + std::to_string(v.first)});
      std::sort(top.rbegin(), top.rend());
      for (size_t i = 0; i < top.size() && i < 6; ++i) { char b[96]; std::snprintf(b, sizeof b, " | %s %.1fms", top[i].second.c_str(), top[i].first); line += b; }
      std::fprintf(stderr, "[nier-perfil] decod. na janela: %u primeiras, %u redecod.%s\n", nFirst, nRe, line.c_str());
      hist.clear(); nFirst = nRe = 0;
    }
  }
  if (!tex.id) glGenTextures(1, &tex.id);
  ActiveUnit(std::max(g_gl.unit, 0));
  glBindTexture(GL_TEXTURE_2D, tex.id);
  g_gl.tex[g_gl.unit] = tex.id;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  const uint8_t* upload = (la || lum) ? lumAlpha.data() : g_pixels.data();
  GLenum glFormat = lum ? GL_LUMINANCE : la ? GL_LUMINANCE_ALPHA : GL_RGBA, glType = GL_UNSIGNED_BYTE;
#ifdef NIER_RENDER_VULKAN
  static const bool useNormalRG = !std::getenv("NIER_RGBA_NORMALS");
  const bool compactNormal = useNormalRG && t.format == xenos::kCTX1 && t.swizzle == 0x688 && nxgl::SupportsNormalRG8();
  if (compactNormal) {
    xenos::PackCtx1RG(g_pixels);
    upload = g_pixels.data();
    glFormat = GL_RG_EXT;
  }
#endif
  // C1-J2 NIER_TEX565=1: textura opaca (alpha 255 em todos os texels) vai como RGB565 — metade da banda de amostragem
  // na Mali-450 (DXT1 decodificado ocupava 4x a banda original em RGBA8).
  static bool tex565 = std::getenv("NIER_TEX565") && std::atoi(std::getenv("NIER_TEX565")) != 0;
  thread_local std::vector<uint16_t> px565;
  if (tex565 && glFormat == GL_RGBA && t.width * t.height >= 64 * 64) {
    const size_t n = size_t(t.width) * t.height;
    bool opaque = true;
    for (size_t i = 0; i < n && opaque; ++i) opaque = g_pixels[i * 4 + 3] == 255;
    if (opaque) {
      px565.resize(n);
      for (size_t i = 0; i < n; ++i) { const uint8_t* q = &g_pixels[i * 4]; px565[i] = uint16_t(((q[0] >> 3) << 11) | ((q[1] >> 2) << 5) | (q[2] >> 3)); }
      glFormat = GL_RGB; glType = GL_UNSIGNED_SHORT_5_6_5; upload = reinterpret_cast<const uint8_t*>(px565.data());
      glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    }
  }
  const bool pot = (t.width & (t.width - 1)) == 0 && (t.height & (t.height - 1)) == 0;
  std::vector<xenos::MipPixels> authored;
  const auto mipStart = mipCount ? Clock::now() : Clock::time_point{};
  for (unsigned level = 0; level < mipCount; ++level) {
    const auto& region = mipRegions[level];
    auto& m = authored.emplace_back();
    m.width = region.fetch.width; m.height = region.fetch.height;
    if (!xenos::DecodeLevelAt(Physical, region.fetch, region.x, region.y, m.rgba)) {
      authored.clear();
      break;
    }
  }
  const double mipDecodeMs = mipCount ? Ms(mipStart, Clock::now()) : 0;
  g_decodeMs += mipDecodeMs;
#ifdef NIER_RENDER_VULKAN
  if (compactNormal) {
    for (auto& level : authored) xenos::PackCtx1RG(level.rgba);
    static bool reported = false;
    if (!reported && !authored.empty()) {
      reported = true;
      std::fprintf(stderr,"[nier-normal] CTX1 %ux%u RG8, %zu níveis do jogo\n", t.width,t.height,authored.size());
    }
  }
#endif
  if (!authored.empty() && std::getenv("NIER_TEXTURE_TRACE")) {
    static unsigned reported = 0;
    if (reported++ < 8) std::fprintf(stderr, "[nier-mips] %ux%u fmt=%u mipBase=%08X levels=%zu\n",
                                      t.width, t.height, t.format, t.mipBase, authored.size());
  }
  const bool mip = !authored.empty() || (g_config.mipmaps && pot && fresh && (t.width > 16 || t.height > 16) &&
                   (filters == 255 || ((filters >> 4) & 3) != 2));
#ifdef NIER_RENDER_VULKAN
  linear = direct && nxgl::UploadLinearRgb(tex.id, t.width, t.height, g_pixels, mip, authored);
#endif
  if (!linear) {
    if (fresh || tex.linearRgb || tex.glFormat != glFormat)
      glTexImage2D(GL_TEXTURE_2D, 0, GLint(glFormat), GLsizei(t.width), GLsizei(t.height), 0, glFormat, glType, upload);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(t.width), GLsizei(t.height), glFormat, glType, upload);
    if (authored.empty()) {
      if (mip) glGenerateMipmap(GL_TEXTURE_2D);
    } else {
      GLenum levelFormat = GL_RGBA;
#ifdef NIER_RENDER_VULKAN
      if (compactNormal) levelFormat = GL_RG_EXT;
#endif
      for (size_t i = 0; i < authored.size(); ++i) {
        const auto& m = authored[i];
        glTexImage2D(GL_TEXTURE_2D, GLint(i + 1), GLint(levelFormat), m.width, m.height, 0,
                     levelFormat, GL_UNSIGNED_BYTE, m.rgba.data());
      }
    }
  }
  tex.linearRgb = linear;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  tex.glFormat = glFormat;
  ++tex.uploads;
  tex.bytes = uint32_t(size_t(t.width) * t.height * (linear ? 32 : 16) / 3);  // pior caso com mips (RGBA16 no caminho linear), p/ o orçamento
  g_uploadMs += Ms(tu, Clock::now()) - mipDecodeMs;
  const bool pointMin = filters != 255 && ((filters >> 2) & 3) == 0;
  const bool blendMips = filters != 255 && ((filters >> 4) & 3) == 1;
  GLenum minFilter = pointMin ? GL_NEAREST : GL_LINEAR;
  if (mip) minFilter = pointMin ? (blendMips ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST)
                                : (blendMips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filters != 255 && (filters & 3) == 0 ? GL_NEAREST : GL_LINEAR);
  const GLint wrap[] = {GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE};
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (pot || t.clampX >= 2) ? wrap[std::min(t.clampX, 2u)] : GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (pot || t.clampY >= 2) ? wrap[std::min(t.clampY, 2u)] : GL_CLAMP_TO_EDGE);
  tex.signature = sig;
  return tex.id;
}

// ---- programas
// ok: opos = MVP * posição. ext: opos = VP * (mundo * posição), com o mundo em 4 linhas fixas (world) ou numa matriz
// 3x4 por instância escolhida por um atributo (relBase + 3 * índice).
struct CullInfo { bool ok = false; int row[4] = {-1, -1, -1, -1}; int posInput = -1; bool ext = false; int world[4] = {-1, -1, -1, -1}; int relBase = -1, idxInput = -1; };
struct HdrUniform { bool active=false;GLint gain=-1,bias=-1;std::array<float,4> lastGain{-1,-1,-1,-1},lastBias{}; };
struct ConstantCache {
  std::vector<float> values;
  std::vector<uint8_t> raw; // populated only for a contiguous guest register bank
};
struct Program {
  std::vector<HdrUniform> hdr;
  ConstantLod lod;
  std::array<uint8_t, 32> filterInstructions;
  GLuint id = 0;
  GLint vc = -1, pc = -1, alphaFunc = -1, alphaRef = -1, wideScale = -1;
  std::vector<std::pair<int, GLint>> bools;    // (índice, local)
  std::vector<std::pair<int, GLint>> samplers; // (fetch slot, local nx_size) — unidade = ordem
  int vcCount = 256, pcCount = 256;
  ConstantCache lastVc, lastPc;  // último banco enviado: glUniform4fv só nas faixas que mudaram
  bool vcSeq = false, pcSeq = false;  // VC[i] está em vc + i (confirmado no link): permite enviar faixas
  std::vector<int8_t> lastBools;      // -1 = nunca enviado
  int lastAlphaFunc = -2; float lastAlphaRef = -1e30f;
  int lutUnit = -1; GLint lutLoc = -1; float lutLast[2] = {-1.f, -1.f};  // composição com curva de tom em tabela (CompLut)
  std::vector<std::pair<float, float>> lastSizes;
  // Textura no VS (paleta de ossos 1024x1 float4): janela de texels em uniformes VT<t>[k], VT<t>_p = (largura, base)
  struct Vtf { int slot; GLint loc, params; int k; };
  std::vector<Vtf> vtf;
  int vsOps = 0;      // operações (vr/sr) no VS final, para o perfil
  bool identityUploaded = false;  // skinning na CPU: paleta de identidade já enviada
  bool dynIndex = false;          // VS final ainda indexa uniforme com expressão não constante (VC[k+addr], VT[...])
  CullInfo cull;      // MVP e atributo de posição reconhecidos (descarte por AABB)
};
// Substitui o stub "nx_sample<t> devolve 0" do tradutor por busca num array de uniformes (a Mali-450 não tem
// textura no vértice). k texels cabem no orçamento de uniformes do VS depois das constantes VC.
// Skinning na CPU (C1-G6, padrão): a paleta vista pelo VS é a identidade (linha r = e_r), o índice é só a linha
// (mod 4) e a CPU entrega posição/direções já transformadas pela matriz misturada dos ossos. NIER_GPU_SKIN=1 volta
// à janela de uniformes por malha (índice dinâmico, caro na Mali).
#ifdef NIER_RENDER_VULKAN
// Vulkan (Mali-G31 lê textura/índice dinâmico no VS): skinning na GPU por padrão. Na CPU a thread de render esperava o
// trabalhador de skinning (Aquário .132: 37 -> 7,7 ms/quadro de replay; gameplay 24,5 -> 30 qps). NIER_CPU_SKIN=1 volta.
bool CpuSkin() { static bool on = std::getenv("NIER_CPU_SKIN") != nullptr; return on; }
#else
bool CpuSkin() { static bool on = std::getenv("NIER_GPU_SKIN") == nullptr; return on; }
#endif
std::string EmulateVertexTextures(const std::string& src, const GuestShader* vs, std::vector<std::pair<int, int>>& slots) {
  std::string out = src;
  if (CpuSkin()) {
    for (int t = 0; t < 32; ++t) {
      if (!(vs->textureMask & (1u << t))) continue;
      std::string n = std::to_string(t);
      std::string stub = "vec4 nx_sample" + n + "(vec2 uv) { return vec4(0.0); }\n";
      size_t at = out.find(stub);
      if (at == std::string::npos) continue;
      // índices de osso e pesos viram constantes no programa (ver SkinConst em ProgramFor): uv é dobrado pelo
      // compilador e o acesso vira VT<n>[const] — sem índice dinâmico de uniforme (GP da Mali, não software).
      // C1-G7: a paleta é a identidade e a linha é (texel mod 4) → linha calculada em ALU, sem uniforme nenhum
      // (nada de índice de uniforme no VS: na MaliGP2 isso cai em vértice por software no driver).
      std::string repl = "vec4 nx_sample" + n + "(vec2 uv) { float k = floor(mod(uv.x * 1024.0 + 0.5, 4.0)); "
        "return vec4(equal(vec4(k), vec4(0.0, 1.0, 2.0, 3.0))); }\n";
      out.replace(at, stub.size(), repl);
      slots.push_back({t, 0});  // k = 0: sem uniformes VT (loc = -1); o slot ainda diz de onde a CPU lê a paleta
    }
    return out;
  }
  int budget = int(g_vsUniformVectors) - int(vs->constMap.size()) - 24;
  static int capK = std::getenv("NIER_VT_K") ? std::atoi(std::getenv("NIER_VT_K")) : 1024;  // emular a Mali no PC: NIER_VT_K=220
  int k = std::clamp(std::min(budget, capK), 32, 1024);  // Mali-450: ~220 (55 ossos); host: 1024
  for (int t = 0; t < 32; ++t) {
    if (!(vs->textureMask & (1u << t))) continue;
    std::string n = std::to_string(t);
    std::string stub = "vec4 nx_sample" + n + "(vec2 uv) { return vec4(0.0); }\n";
    size_t at = out.find(stub);
    if (at == std::string::npos) continue;
    std::string repl = "uniform vec4 VT" + n + "[" + std::to_string(k) + "];\nuniform vec2 VT" + n + "_p;\n"
      "vec4 nx_sample" + n + "(vec2 uv) { return VT" + n + "[int(clamp(uv.x * VT" + n + "_p.x + 0.001 - VT" + n + "_p.y, 0.0, " + std::to_string(k - 1) + ".0))]; }\n";
    out.replace(at, stub.size(), repl);
    slots.push_back({t, k});
  }
  return out;
}
struct ProgramKey { uint64_t shader, gamma; uint32_t hdr; bool operator==(const ProgramKey&) const = default; };
struct ProgramHash { size_t operator()(const ProgramKey& k) const { return k.shader ^ (k.gamma * 0x9E3779B97F4A7C15ull) ^ (uint64_t(k.hdr)*0xD6E8FEB86659FD93ull); } };
std::unordered_map<ProgramKey, Program, ProgramHash> g_programs;

// Variante sem alpha test (alphaTest = false): o bloco "bool pass … if (!pass) discard;" sai do PS. Na Mali-450 um
// `discard` presente no shader desliga o early-Z/descarte de fragmentos escondidos mesmo que nunca execute.
std::string StripAlphaTest(const std::string& src) {
  size_t a = src.find("    bool pass = alphaFunc == 7");
  size_t b = src.find("    if (!pass) discard;\n");
  if (a == std::string::npos || b == std::string::npos || b < a) return src;
  return src.substr(0, a) + src.substr(b + std::strlen("    if (!pass) discard;\n"));
}
// r[N] (índices sempre estáticos no tradutor) vira variáveis r0..rN: compiladores antigos (MaliGP2/Mali-450)
// tratam arrays como memória e não cabem no limite de 512 palavras; variáveis soltas são alocadas em registros.
std::string ScalarizeRegisters(const std::string& src) {
  static bool keep = std::getenv("NIER_KEEP_REG_ARRAY") != nullptr;
  if (keep) return src;
  const std::string decl = "    vec4 r[";
  size_t a = src.find(decl);
  if (a == std::string::npos) return src;
  size_t b = src.find("];\n", a);
  int n = std::atoi(src.c_str() + a + decl.size());
  if (b == std::string::npos || n <= 0 || n > 64) return src;
  size_t loopEnd = src.find("\n", b + 3);  // linha "for (int i = 0; i < n; i++) r[i] = vec4(0.0);"
  if (loopEnd == std::string::npos) return src;
  std::string out = src.substr(0, a) + "    vec4 ";
  for (int i = 0; i < n; ++i) out += "r" + std::to_string(i) + " = vec4(0.0)" + (i + 1 < n ? ", " : ";\n");
  std::string rest = src.substr(loopEnd + 1);
  std::string res; res.reserve(rest.size());
  for (size_t i = 0; i < rest.size();) {
    if (rest[i] == 'r' && i + 1 < rest.size() && rest[i + 1] == '[' && (i == 0 || !std::isalnum(uint8_t(rest[i - 1])) && rest[i - 1] != '_')) {
      size_t j = i + 2; while (j < rest.size() && std::isdigit(uint8_t(rest[j]))) ++j;
      if (j < rest.size() && rest[j] == ']' && j > i + 2) { res += "r" + rest.substr(i + 2, j - i - 2); i = j + 1; continue; }
    }
    res += rest[i++];
  }
  return out + res;
}
// Saídas v<i> do VS que o PS não lê: as atribuições saem do VS (o compilador descarta o cálculo morto; a Mali GP
// deixa de escrever varyings inúteis).
std::string StripUnusedVaryings(const std::string& src, uint8_t psInputMask) {
  static bool keep = std::getenv("NIER_KEEP_VARYINGS") != nullptr;
  if (keep || psInputMask == 0xFF) return src;
  std::string out; out.reserve(src.size());
  size_t at = 0;
  while (at < src.size()) {
    size_t end = src.find('\n', at); if (end == std::string::npos) end = src.size();
    std::string_view line(src.data() + at, end - at);
    bool drop = false;
    size_t p = line.find_first_not_of(' ');
    if (p != std::string_view::npos && p + 1 < line.size() && line[p] == 'v' && std::isdigit(uint8_t(line[p + 1])) && (p + 2 == line.size() || line[p + 2] == '.' || line[p + 2] == ' ')) {
      int v = line[p + 1] - '0';
      size_t eq = line.find(" = ", p);
      if (v < 8 && eq != std::string_view::npos && !((psInputMask >> v) & 1)) drop = true;
    }
    if (!drop) { out.append(line); out.push_back('\n'); }
    at = end + 1;
  }
  return out;
}
// Descarte por volume no CPU: reconhece no VS traduzido "opos.c = dot(VC[k].s, r[n].s)" nas 4 componentes e
// "r[n].xyz = a<m>.xyz, w = 1" (posição = atributo m); as 4 linhas VC[k] (índices compactados) são a MVP.
CullInfo ParseCullRegex(const std::string& src) {
  CullInfo ci;
  static const std::regex opos(R"(vec4 va = VC\[(\d+)\]\.(\w+);\n\s*vec4 vb = r\[(\d+)\]\.(\w+);\n\s*vec4 vr = vec4\(dot\(va, vb\)\);\n\s*opos\.([xyzw]) = vr\.)");
  int reg = -1;
  for (auto it = std::sregex_iterator(src.begin(), src.end(), opos); it != std::sregex_iterator(); ++it) {
    const auto& m = *it;
    if (m[2].str() != m[4].str()) return ci;
    std::string axes = m[2].str();
    std::sort(axes.begin(),axes.end());
    if (axes != "wxyz") return ci;  // swizzles diferentes: o dot não é o produto direto
    int r = std::stoi(m[3].str());
    if (reg >= 0 && r != reg) return ci;
    reg = r;
    ci.row["xyzw"s.find(m[5].str()[0])] = std::stoi(m[1].str());
  }
  if (reg < 0 || ci.row[0] < 0 || ci.row[1] < 0 || ci.row[2] < 0 || ci.row[3] < 0) return ci;
  auto posOf = [&](int r) {
    std::regex pos("r\\[" + std::to_string(r) + "\\]\\.x = a(\\d+)\\.x;\\n\\s*r\\[" + std::to_string(r) + "\\]\\.y = a(\\d+)\\.y;\\n\\s*r\\[" + std::to_string(r) + "\\]\\.z = a(\\d+)\\.z;\\n\\s*r\\[" + std::to_string(r) + "\\]\\.w = 1\\.0;");
    std::smatch m;
    if (!std::regex_search(src, m, pos) || m[1].str() != m[2].str() || m[1].str() != m[3].str()) return -1;
    return std::stoi(m[1].str());
  };
  auto straight = [](std::string a, const std::string& b) { if (a != b) return false; std::sort(a.begin(), a.end()); return a == "wxyz"; };
  ci.posInput = posOf(reg);
  if (ci.posInput >= 0) { ci.ok = true; return ci; }
  const std::string dst = "r\\[" + std::to_string(reg) + "\\]\\.([xyzw]) = vr\\.";
  const std::string mid = "\\.(\\w+);\\n\\s*vec4 vb = r\\[(\\d+)\\]\\.(\\w+);\\n\\s*vec4 vr = vec4\\(dot\\(va, vb\\)\\);\\n\\s*";
  int from = -1, n = 0;
  std::regex fixed("vec4 va = VC\\[(\\d+)\\]" + mid + dst);
  for (auto it = std::sregex_iterator(src.begin(), src.end(), fixed); it != std::sregex_iterator(); ++it) {
    const auto& m = *it; const size_t k = std::string("xyzw").find(m[5].str()[0]); const int q = std::stoi(m[3].str());
    if (!straight(m[2].str(), m[4].str()) || ci.world[k] >= 0 || (from >= 0 && q != from)) { n = -100; break; }
    ci.world[k] = std::stoi(m[1].str()); from = q; ++n;
  }
  if (n == 4 && from != reg && (ci.posInput = posOf(from)) >= 0) { ci.ext = true; return ci; }
  std::regex inst("vec4 va = VC\\[nx_clamp_int\\((\\d+) \\+ addr, \\d+, \\d+\\)\\]" + mid + dst);
  int rel[3] = {-1, -1, -1}; from = -1; n = 0;
  for (auto it = std::sregex_iterator(src.begin(), src.end(), inst); it != std::sregex_iterator(); ++it) {
    const auto& m = *it; const size_t k = std::string("xyzw").find(m[5].str()[0]); const int q = std::stoi(m[3].str());
    if (k > 2 || !straight(m[2].str(), m[4].str()) || rel[k] >= 0 || (from >= 0 && q != from)) return ci;
    rel[k] = std::stoi(m[1].str()); from = q; ++n;
  }
  if (n != 3 || rel[1] != rel[0] + 1 || rel[2] != rel[0] + 2 || from == reg) return ci;
  // índice: r[a].c = aK.x; sr = nx_trunc(r[a].c); r[b].d = sr; r[..] = 3 * r[b].d; addr = esse valor
  static const std::regex index(R"(float sa = r\[(\d+)\]\.(\w), sb = r\[\d+\]\.\w;\n\s*float sr = nx_trunc\(sa\);[\s\S]{0,160}?float sa = vec4\(([^)]*)\)\.(\w), sb = r\[\d+\]\.\w;\n\s*float sr = sa \* sb;)");
  std::smatch m;
  if (!std::regex_search(src, m, index)) return ci;
  { std::string v = m[3].str(); int k = int(std::string("xyzw").find(m[4].str()[0])); for (; k > 0; --k) { size_t at = v.find(','); if (at == std::string::npos) return ci; v = v.substr(at + 1); } if (std::atof(v.c_str()) != 3.0) return ci; }
  std::regex src1("r\\[" + m[1].str() + "\\]\\." + m[2].str() + " = a(\\d+)\\.x;");
  std::smatch mi;
  if (!std::regex_search(src, mi, src1)) return ci;
  if ((ci.posInput = posOf(from)) < 0) return ci;
  ci.idxInput = std::stoi(mi[1].str()); ci.relBase = rel[0]; ci.ext = true;
  return ci;
}

struct ShaderText {
  std::string_view rest;

  bool Take(std::string_view text) {
    if (!rest.starts_with(text)) return false;
    rest.remove_prefix(text.size());
    return true;
  }
  bool NextLine() {
    if (!Take("\n")) return false;
    while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front()))) rest.remove_prefix(1);
    return true;
  }
  std::string_view Word() {
    size_t end = 0;
    while (end < rest.size() && (std::isalnum(static_cast<unsigned char>(rest[end])) || rest[end] == '_')) ++end;
    const auto value = rest.substr(0, end);
    rest.remove_prefix(end);
    return value;
  }
  bool Number(int& value) {
    if (rest.empty() || rest.front() < '0' || rest.front() > '9') return false;
    const auto end = rest.data() + rest.size();
    const auto parsed = std::from_chars(rest.data(), end, value);
    if (parsed.ec != std::errc{}) return false;
    rest.remove_prefix(size_t(parsed.ptr - rest.data()));
    return true;
  }
};

struct CullDot {
  int constant = -1, source = -1, destination = -1;
  unsigned component = 0;
  bool relative = false, straight = false;
};

std::vector<CullDot> CullDots(std::string_view src) {
  constexpr std::string_view prefix = "vec4 va = VC[";
  constexpr std::string_view axes = "xyzw";
  std::vector<CullDot> dots;
  for (size_t at = 0; (at = src.find(prefix, at)) != src.npos; at += prefix.size()) {
    ShaderText line{src.substr(at + prefix.size())};
    CullDot dot;
    dot.relative = line.Take("nx_clamp_int(");
    if (!line.Number(dot.constant)) continue;
    if (dot.relative) {
      int ignored;
      if (!line.Take(" + addr, ") || !line.Number(ignored) || !line.Take(", ") ||
          !line.Number(ignored) || !line.Take(")")) continue;
    }
    if (!line.Take("].")) continue;
    const auto swizzle = line.Word();
    if (swizzle.empty() || !line.Take(";") || !line.NextLine() ||
        !line.Take("vec4 vb = r[") || !line.Number(dot.source) || !line.Take("].")) continue;
    const auto other = line.Word();
    if (other.empty() || !line.Take(";") || !line.NextLine() ||
        !line.Take("vec4 vr = vec4(dot(va, vb));") || !line.NextLine()) continue;
    if (!line.Take("opos.")) {
      if (!line.Take("r[") || !line.Number(dot.destination) || !line.Take("].")) continue;
    }
    if (line.rest.empty()) continue;
    const size_t component = axes.find(line.rest.front());
    if (component == axes.npos) continue;
    line.rest.remove_prefix(1);
    if (!line.Take(" = vr.")) continue;
    dot.component = unsigned(component);
    dot.straight = swizzle == other && swizzle.size() == 4 &&
                   std::all_of(axes.begin(), axes.end(), [&](char axis) { return swizzle.find(axis) != swizzle.npos; });
    dots.push_back(dot);
  }
  return dots;
}

int CullPositionInput(std::string_view src, int reg) {
  const std::string r = "r[" + std::to_string(reg) + "].";
  const std::string prefix = r + "x = a";
  for (size_t at = 0; (at = src.find(prefix, at)) != src.npos; at += prefix.size()) {
    ShaderText line{src.substr(at + prefix.size())};
    int x, y, z;
    if (line.Number(x) && line.Take(".x;") && line.NextLine() && line.Take(r) &&
        line.Take("y = a") && line.Number(y) && line.Take(".y;") && line.NextLine() &&
        line.Take(r) && line.Take("z = a") && line.Number(z) && line.Take(".z;") &&
        line.NextLine() && line.Take(r) && line.Take("w = 1.0;")) return x == y && y == z ? x : -1;
  }
  return -1;
}

CullInfo ParseCull(const std::string& src) {
  static const bool fast = [] {
    const char* value = std::getenv("NIER_SHADER_FAST_PARSE");
    return !value || std::strcmp(value, "0") != 0;
  }();
  if (!fast) return ParseCullRegex(src);
  CullInfo ci;
  int reg = -1;
  const auto dots = CullDots(src);
  for (const auto& dot : dots) {
    if (dot.relative || dot.destination >= 0) continue;
    if (!dot.straight || (reg >= 0 && reg != dot.source)) return ci;
    reg = dot.source;
    ci.row[dot.component] = dot.constant;
  }
  if (reg < 0 || std::any_of(std::begin(ci.row), std::end(ci.row), [](int row) { return row < 0; })) return ci;
  ci.posInput = CullPositionInput(src, reg);
  if (ci.posInput >= 0) { ci.ok = true; return ci; }

  int from = -1, count = 0;
  for (const auto& dot : dots) {
    if (dot.relative || dot.destination != reg) continue;
    if (!dot.straight || ci.world[dot.component] >= 0 || (from >= 0 && dot.source != from)) {
      count = 0;
      break;
    }
    ci.world[dot.component] = dot.constant;
    from = dot.source;
    ++count;
  }
  if (count == 4 && from != reg && (ci.posInput = CullPositionInput(src, from)) >= 0) {
    ci.ext = true;
    return ci;
  }
  // The bone-index pattern is only relevant if the preceding relative dots exist.
  if (std::any_of(dots.begin(), dots.end(), [reg](const CullDot& dot) {
        return dot.relative && dot.destination == reg;
      })) return ParseCullRegex(src);
  return ci;
}
const CullInfo& CullInfoFor(const GuestShader& vs) {
  // The position transform belongs to the vertex shader and is shared by its
  // material variants. Parsing again on every program link stalls scene entry.
  static std::unordered_map<uint64_t, CullInfo> infos;
  auto [it, inserted] = infos.try_emplace(vs.key);
  if (inserted) it->second = ParseCull(vs.source);
  return it->second;
}
// C1-G8: VS com paleta de ossos em constantes (VC[B+addr], VC[B+1+addr], VC[B+2+addr], addr = 3 * índice do osso).
// Com o skinning na CPU o VS lê as linhas da identidade como literais (e0/e1/e2): nenhum índice dinâmico de uniforme.
// A saída do VS fica (Σ pesos do shader) × posição pré-misturada = a mesma de antes quando os pesos somam 1.
struct RelSkinInfo { bool ok = false; int base = 0; int bones = 0; };
const RelSkinInfo& RelSkinFor(const GuestShader* vs) {
  static const RelSkinInfo unused{};
  static const bool off = std::getenv("NIER_NO_REL_SKIN") != nullptr;
  if (off || !vs->relativeConstants || !CpuSkin()) return unused;
  static std::unordered_map<uint64_t, RelSkinInfo> cache;  // uma análise por VS (não é por quadro)
  static std::mutex mx; std::lock_guard<std::mutex> lk(mx);  // thread do jogo (captura) e thread GL (referências estáveis)
  auto [it, inserted] = cache.try_emplace(vs->key);
  RelSkinInfo& r = it->second;
  if (!inserted) return r;
  static const std::regex refRe(R"(VC\[nx_clamp_int\((\d+) \+ addr, 0, \d+\)\])");
  static const std::regex saRe(R"(float sa = ([^,]+), sb = [^;]+;\s*\n\s*addr = )");
  std::set<int> ks; size_t refs = 0;
  for (std::sregex_iterator m(vs->source.begin(), vs->source.end(), refRe), e; m != e; ++m) { ks.insert(std::stoi((*m)[1])); ++refs; }
  size_t addrUses = 0;
  for (size_t at = 0; (at = vs->source.find("+ addr", at)) != std::string::npos; at += 6) ++addrUses;
  if (ks.size() != 3 || *ks.rbegin() - *ks.begin() != 2 || addrUses != refs) return r;
  std::set<std::string> srcs;
  for (std::sregex_iterator m(vs->source.begin(), vs->source.end(), saRe), e; m != e; ++m) srcs.insert((*m)[1]);
  if (srcs.empty() || srcs.size() > 4) return r;
  r.ok = true; r.base = *ks.begin(); r.bones = int(srcs.size());
  return r;
}
std::string RelSkinSource(const std::string& src, int base) {
  static const std::regex refRe(R"(VC\[nx_clamp_int\((\d+) \+ addr, 0, \d+\)\])");
  static const char* rows[3] = {"vec4(1.0, 0.0, 0.0, 0.0)", "vec4(0.0, 1.0, 0.0, 0.0)", "vec4(0.0, 0.0, 1.0, 0.0)"};
  std::string out; size_t last = 0;
  for (std::sregex_iterator m(src.begin(), src.end(), refRe), e; m != e; ++m) {
    out.append(src, last, size_t(m->position()) - last);
    out += rows[std::clamp(std::stoi((*m)[1]) - base, 0, 2)];
    last = size_t(m->position() + m->length());
  }
  out.append(src, last, std::string::npos);
  return out;
}
bool NoFog() {
  static const bool enabled = [] {
    const char* value = std::getenv("NIER_NO_FOG");
    return value && std::strcmp(value, "1") == 0;
  }();
  return enabled;
}
// Curva de tom da composição em tabela 1D: f(C) = C < limiar ? |C|^eBaixo : |C + desvio|^eAlto + soma, de 0 até o
// primeiro C com f >= 1 (acima disso o alvo de 8 bits satura). 2048 entradas de 16 bits, filtro linear.
constexpr uint64_t kCompositionPs = 0x7103C46AF19A86E9ull;
constexpr uint64_t kTempleStatuePs = 0xb5914c65c1030468ull;
constexpr std::string_view kMissingCubeRgbR1 =
    "vec4 tex = vec4(0.5, 0.5, 0.5, 1.0);\n"
    "        r[1].x = tex.x;\n"
    "        r[1].y = tex.y;\n"
    "        r[1].z = tex.z;";

void PreserveTempleDiffuse(std::string& source, uint64_t shaderKey) {
  if (shaderKey != kTempleStatuePs) return;
  static const bool fallback = [] {
    const char* value = std::getenv("NIER_TEMPLE_REFLECTION_FALLBACK");
    return !value || std::strcmp(value, "0") != 0;
  }();
  if (!fallback) return;
  // The private translator substitutes gray RGB for the unsupported cube fetch.
  // This material uses that result as radiance. Without a cube sample, keep its
  // lit diffuse branch. The original reflection remains when the fetch is implemented.
  constexpr std::string_view cubeBlend =
      "vec4 va = r[1].xyzz;\n"
      "        vec4 vb = r[8].yyyy;\n"
      "        vec4 vc = r[0].xzyy;";
  if (source.find(kMissingCubeRgbR1) == source.npos) return;
  const auto blend = source.find(cubeBlend);
  if (blend == source.npos) return;
  constexpr std::string_view weight = "r[8].yyyy";
  const auto at = source.find(weight, blend);
  source.replace(at, weight.size(), "vec4(0.0)");
}

void PreserveTempleEyeDiffuse(std::string& source, uint64_t vs, uint64_t ps) {
  if (ps != 0xee47d2cc6f7bd5ebull ||
      (vs != 0x52e6dcc10e0fa1a0ull && vs != 0x41e815f73bb44c7eull)) return;
  static const bool fallback = [] {
    const char* value = std::getenv("NIER_TEMPLE_EYE_REFLECTION_FALLBACK");
    return !value || std::strcmp(value, "0") != 0;
  }();
  if (!fallback || source.find(kMissingCubeRgbR1) == source.npos) return;
  constexpr std::string_view cubeBlend =
      "vec4 va = r[1].xyzz;\n"
      "        vec4 vb = r[6].yyyy;\n"
      "        vec4 vc = r[0].xzyy;";
  const auto blend = source.find(cubeBlend);
  if (blend == source.npos) return;
  // The eye meshes share this PS with the lock. Select their diffuse, normal
  // and material map sizes so the lock's 256/512/128 textures keep their light.
  constexpr std::string_view weight = "r[6].yyyy";
  const auto at = source.find(weight, blend);
  source.replace(at, weight.size(),
                 "r[6].yyyy * (all(equal(nx_size7, vec2(64.0))) && "
                 "all(equal(nx_size8, vec2(128.0))) && all(equal(nx_size9, vec2(64.0))) ? 0.0 : 1.0)");
}

bool IsCharacterBodyShader(uint64_t vs, uint64_t ps) {
  return vs == 0x41e815f73bb44c7eull &&
         (ps == 0x46c3d3b53aec8429ull || ps == 0x7c9b4215fd6e07fcull);
}

void PreserveCharacterDiffuse(std::string& source, uint64_t vs, uint64_t ps) {
  if (!IsCharacterBodyShader(vs, ps)) return;
  static const bool fallback = [] {
    const char* value = std::getenv("NIER_CHARACTER_REFLECTION_FALLBACK");
    return !value || std::strcmp(value, "0") != 0;
  }();
  if (!fallback) return;
  constexpr std::string_view missingCube =
      "vec4 tex = vec4(0.5, 0.5, 0.5, 1.0);\n"
      "        r[5].x = tex.x;\n"
      "        r[5].y = tex.y;\n"
      "        r[5].z = tex.z;";
  constexpr std::string_view cubeBlend =
      "vec4 va = r[0].wwww;\n"
      "        vec4 vb = r[0].xyzz;\n"
      "        vec4 vc = r[1].xzyy;";
  if (source.find(missingCube) == source.npos) return;
  const auto blend = source.find(cubeBlend);
  if (blend == source.npos) return;
  constexpr std::string_view weight = "r[0].wwww";
  const auto at = source.find(weight, blend);
  // The unsupported cube supplies 0.5 in every color channel. Preserve the
  // authored blend while that stand-in remains below unit radiance at full
  // weight. Above that point, retain the lit diffuse rather than adding gray.
  source.replace(at, weight.size(),
                 "r[0].wwww * (1.0 - step(2.0, max(PC[0].x, max(PC[0].y, PC[0].z))))");
}

bool CompLutOn() {
#ifdef NIER_RENDER_VULKAN
  static const bool on = std::getenv("NIER_NO_COMP_LUT") == nullptr;
#else
  static const bool on = false;
#endif
  return on;
}
GLuint g_compLut = 0; float g_compLutParams[5] = {0, 0, 0, 0, 0}; float g_compLutScale = 1.0f;
constexpr int kCompLutN = 2048;
void UpdateCompLut(const float prm[5]) {  // eBaixo, eAlto, desvio, soma, limiar
  if (g_compLut && !std::memcmp(prm, g_compLutParams, sizeof g_compLutParams)) return;
  std::memcpy(g_compLutParams, prm, sizeof g_compLutParams);
  auto f = [&](double c) { return c < double(prm[4]) ? std::pow(std::fabs(c), double(prm[0])) : std::pow(std::fabs(c + double(prm[2])), double(prm[1])) + double(prm[3]); };
  double hi = 1.0; while (hi < 32.0 && !(f(hi) >= 1.0)) hi *= 2.0;
  if (f(hi) >= 1.0) { double lo = 0.0; for (int i = 0; i < 40; ++i) { double mid = 0.5 * (lo + hi); if (f(mid) >= 1.0) hi = mid; else lo = mid; } }
  hi = std::clamp(hi, 1e-3, 32.0);
  static std::vector<uint16_t> px; px.resize(kCompLutN);
  for (int i = 0; i < kCompLutN; ++i) { double v = f(double(i) / double(kCompLutN - 1) * hi); px[i] = uint16_t(std::lround(std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 1.0) * 65535.0)); }
  g_compLutScale = float(1.0 / hi);
  if (!g_compLut) glGenTextures(1, &g_compLut);
  ActiveUnit(15);
  glBindTexture(GL_TEXTURE_2D, g_compLut); g_gl.tex[15] = g_compLut;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, kCompLutN, 1, 0, GL_LUMINANCE, GL_UNSIGNED_SHORT, px.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
// T7 is the diffuse map of these village character/weapon materials. Modify
// the sampled diffuse RGB before the original lighting, cutout and HDR packing.
void CharacterDiffuseVariant(std::string& source, uint64_t vs, uint64_t ps) {
#ifdef NIER_RENDER_VULKAN
  static const bool enabled = [] {
    const char* value = std::getenv("NIER_CHARACTER_DETAIL");
    return !value || std::strcmp(value, "0") != 0;
  }();
  const bool body = IsCharacterBodyShader(vs, ps);
  const bool equipment = vs == 0xc814d8670c79025full && ps == 0xb3e50031ff46cbacull;
  if (!enabled || (!body && !equipment)) return;
  const size_t sample = source.find("vec4 tex = nx_sample7(");
  const size_t end = source.find(';', sample);
  if (end == std::string::npos) return;
  source.insert(end + 1,
                "\n        tex.rgb = mix(tex.rgb, sqrt(max(tex.rgb, vec3(0.0))), 0.60);");
  if (g_config.renderWidth < 1280) {
    constexpr char lookup[] = "texture2D(T7,uv)";
    const size_t uv = source.find(lookup);
    if (uv != std::string::npos) source.replace(uv, sizeof(lookup) - 1, "texture2D(T7,uv,-0.5)");
  }
#endif
}
double g_programMs = 0; bool g_programDeferable = false;  // orçamento de criação do quadro
Program* ProgramFor(const GuestShader* vs, const GuestShader* ps, bool flat = false, bool alphaTest = true, int skinConst = 0, int relBase = -1, uint64_t gammaChannels = 0, uint32_t hdrChannels = 0, bool noDiscard = false) {
  ProgramKey key{(vs->key * 0x9E3779B97F4A7C15ull ^ ps->key) + (flat ? 1 : 0) + (alphaTest ? 0 : 2) + (uint64_t(skinConst) << 3) + (relBase >= 0 ? 4 : 0) + (noDiscard ? (1ull << 62) : 0), gammaChannels, hdrChannels};
  auto it = g_programs.find(key);
  if (it != g_programs.end()) return it->second.id ? &it->second : nullptr;
  static const bool timeShaders = std::getenv("NIER_SHADER_TIMING") != nullptr;
  static const bool timeAll = timeShaders && std::atoi(std::getenv("NIER_SHADER_TIMING")) >= 2;
  const auto linkStart = timeShaders ? Clock::now() : Clock::time_point{};
  const uint64_t linkCpu = timeAll ? ThreadCpuNs() : 0;
  // Durante o jogo, no máximo ~12 ms de programas novos por quadro em desenho 3D opaco: o resto entra nos próximos
  // (até 6 quadros depois). Sem isso um giro de câmera cria ~20 de uma vez e congela 200 ms. NIER_PROGRAM_BUDGET=0 desliga.
  static const double budget = std::getenv("NIER_PROGRAM_BUDGET") ? std::atof(std::getenv("NIER_PROGRAM_BUDGET")) : 12.0;
  if (budget > 0 && g_programDeferable && g_programs.size() > 40 && g_programMs >= budget) {
    static std::unordered_map<uint64_t, uint64_t> firstAsk;
    if (firstAsk.size() > 4096) firstAsk.clear();
    auto [ask, fresh] = firstAsk.try_emplace(key.shader ^ key.gamma * 31 ^ key.hdr, g_frames.load());
    if (g_frames.load() - ask->second < 6) return nullptr;
  }
  struct Spent { Clock::time_point t = Clock::now(); ~Spent() { g_programMs += Ms(t, Clock::now()); } } spent;
  Program& p = g_programs[key];
  p.lod = ParseConstantLod(vs->source,ps->source);
  if(p.lod.index>=0) { if(size_t(p.lod.index)<vs->constMap.size())p.lod.index=vs->constMap[p.lod.index];else p.lod.index=-1; }
  char vn[40], pn[40];
  std::snprintf(vn, sizeof vn, "%016llX_vs", (unsigned long long)vs->key);
  std::snprintf(pn, sizeof pn, "%016llX_ps%s", (unsigned long long)ps->key, alphaTest ? "" : "_na");
  static const char* flatPs = "#version 100\nprecision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n";
  std::string pixelSource = ps->source;
  p.filterInstructions.fill(255);
  size_t note;
  while ((note = pixelSource.find("// NIER_FILTER ")) != std::string::npos) {
    unsigned slot = 0, mode = 0;
    if (std::sscanf(pixelSource.c_str()+note, "// NIER_FILTER %u %u", &slot, &mode) == 2 && slot < 32 && mode < 64) {
      uint8_t& value = p.filterInstructions[slot];
      value = (value == 255 || value == mode) ? uint8_t(mode) : 254;
    }
    const size_t begin = pixelSource.rfind('\n',note) + 1;
    const size_t end = pixelSource.find('\n',note);
    pixelSource.erase(begin,end == std::string::npos ? end : end+1-begin);
  }
  PreserveTempleDiffuse(pixelSource, ps->key);
  PreserveTempleEyeDiffuse(pixelSource, vs->key, ps->key);
  PreserveCharacterDiffuse(pixelSource, vs->key, ps->key);
  static const bool limitCubeRadiance = [] {
    const char* value = std::getenv("NIER_CUBE_RADIANCE_LIMIT");
    return !value || std::strcmp(value, "0") != 0;
  }();
  if (limitCubeRadiance) {
    const auto stats = LimitMissingCubeRadiance(pixelSource);
    if (MaterialAudit() && stats.stubs)
      std::fprintf(stderr, "[nier-material] cubemap ps=%016llx gain=%d stubs=%u RGB=%u limited=%u\n",
                   static_cast<unsigned long long>(ps->key), int(stats.finalGain),
                   stats.stubs, stats.rgbStubs, stats.limited);
  }
  std::string psSource = ScalarizeRegisters(HdrTextureVariant(TextureGammaVariant(alphaTest ? pixelSource : StripAlphaTest(pixelSource),ps->textureMask,gammaChannels),ps->textureMask,hdrChannels));
  CharacterDiffuseVariant(psSource, vs->key, ps->key);
  if (noDiscard) for (size_t at = 0; (at = psSource.find("discard;", at)) != std::string::npos;) psSource.replace(at, 8, ";       ");  // AB: sem discard
  const bool compLut = CompLutOn() && ps->key == kCompositionPs && !flat;
  if (compLut) {
    // Composição final (bloom + exposição + curva de tom de duas faixas): as 6 potências por pixel da curva viram 3
    // leituras de uma tabela 1D (T15, gerada das constantes PC[1]/PC[2] do desenho). 5,6 -> 3,1 ciclos na Mali-G31.
    const size_t m = psSource.find("void main()");
    if (m != std::string::npos) psSource = psSource.substr(0, m) +
        "uniform sampler2D T15;\nuniform vec2 nx_lut;\n"
        "void main()\n{\n"
        "    vec2 uv = v0.xy;\n"
        "    vec4 t1 = nx_sample1(uv);\n"
        "    vec4 sc = nx_sample0(uv);\n"
        "    vec3 S = sc.xyz * (sc.w * -31.0 + 32.0);\n"
        "    vec3 B = t1.xyz * (t1.w * -31.0 + 32.0);\n"
        "    float L = dot(B, vec3(0.298911989, 0.586610973, 0.114478));\n"
        "    float k = clamp(exp2(log2(abs(L)) * PC[0].z), 0.0, 1.0);\n"
        "    highp vec3 C = ((B * PC[0].y - S) * (k * PC[0].x) + S) * nx_lut.x + nx_lut.y;\n"
        "    color0 = vec4(texture2D(T15, vec2(C.x, 0.5)).x, texture2D(T15, vec2(C.y, 0.5)).x, texture2D(T15, vec2(C.z, 0.5)).x, sc.w);\n"
        "}\n";
  }
  std::vector<std::pair<int, int>> vtfSlots;
  static bool noVtf = std::getenv("NIER_NO_VTF") != nullptr;  // A/B na Mali: textura no VS devolve 0 (sem índice dinâmico de uniformes)
  std::string vsBase = relBase >= 0 ? RelSkinSource(vs->source, relBase) : vs->source;
  if (NoFog()) {
    static const char* exceptions = std::getenv("NIER_FOG_KEEP_VS");
    if (!exceptions || !PreserveShaderFog(vs->key, exceptions)) DisableDistanceFog(vsBase);
  }
  std::string vsSource = ScalarizeRegisters(StripUnusedVaryings((vs->textureMask && !noVtf) ? EmulateVertexTextures(vsBase, vs, vtfSlots) : vsBase, flat ? 0xFF : ps->inputMask));
  if (skinConst > 0) {
    // skinning na CPU: atributo de índices de osso = 0, pesos = (1,0,0,0); o resto do VS fica igual (paleta identidade)
    int idxIn = (skinConst - 1) >> 8, wIn = (skinConst - 1) & 0xFF;
    auto constify = [&](int i, const char* value) {
      std::string decl = "attribute vec4 a" + std::to_string(i) + ";\n";
      size_t at = vsSource.find(decl);
      if (at != std::string::npos) vsSource.replace(at, decl.size(), "const vec4 a" + std::to_string(i) + " = " + value + ";\n");
    };
    constify(idxIn, "vec4(0.0)");
    constify(wIn, "vec4(1.0, 0.0, 0.0, 0.0)");
  }
  p.dynIndex = vsSource.find("VC[nx_clamp_int(") != std::string::npos || vsSource.find("VT0[int(") != std::string::npos ||
               vsSource.find("[int(clamp(uv.x") != std::string::npos;
  const auto linkText = timeShaders ? Clock::now() : Clock::time_point{};
  p.cull = CullInfoFor(*vs);
  const auto linkCull = timeShaders ? Clock::now() : Clock::time_point{};
  for (size_t at = 0; (at = vsSource.find(" vr = ", at)) != std::string::npos; at += 6) ++p.vsOps;
  for (size_t at = 0; (at = vsSource.find(" sr = ", at)) != std::string::npos; at += 6) ++p.vsOps;
  const char* const fragmentSource = flat ? flatPs : psSource.c_str();
#ifdef NIER_RENDER_VULKAN
  // The Vulkan link checks both translations. Queue them before consulting either result.
  GLuint v = StartShader(GL_VERTEX_SHADER, vsSource.c_str()), f = StartShader(GL_FRAGMENT_SHADER, fragmentSource);
#else
  GLuint v = CompileShader(GL_VERTEX_SHADER, vsSource.c_str(), vn), f = CompileShader(GL_FRAGMENT_SHADER, fragmentSource, pn);
#endif
  if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return nullptr; }
  p.id = glCreateProgram();
  if (MaterialAudit())
    std::fprintf(stderr, "[nier-material] programa=%u quadro=%llu vs=%016llx ps=%016llx\n", p.id,
                 static_cast<unsigned long long>(g_frames.load()),
                 static_cast<unsigned long long>(vs->key), static_cast<unsigned long long>(ps->key));
  glAttachShader(p.id, v); glAttachShader(p.id, f);
  for (uint32_t i = 0; i < vs->inputs.size() && i < kMaxInputs; ++i) glBindAttribLocation(p.id, i, ("a" + std::to_string(i)).c_str());
  ++g_programsLinked;
  const auto linkComp = timeShaders ? Clock::now() : Clock::time_point{};
  glLinkProgram(p.id);  // LEVE_OK: ligar só na 1ª vez do programa (cache g_programs)
  const auto linkDone = timeShaders ? Clock::now() : Clock::time_point{};
  glDeleteShader(v); glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096]; glGetProgramInfoLog(p.id, sizeof log, nullptr, log);
    std::fprintf(stderr, "[nier-gl] link %s/%s falhou: %s\n", vn, pn, log);
    glDeleteProgram(p.id); p.id = 0; return nullptr;
  }
  glUseProgram(p.id);
  g_gl.program = p.id;
  p.vc = glGetUniformLocation(p.id, "VC");
  p.pc = glGetUniformLocation(p.id, "PC");
  p.alphaFunc = glGetUniformLocation(p.id, "alphaFunc");
  p.alphaRef = glGetUniformLocation(p.id, "alphaRef");
  p.wideScale = glGetUniformLocation(p.id, "wideScale");
  GLint count = 0;
  glGetProgramiv(p.id, GL_ACTIVE_UNIFORMS, &count);
  for (GLint i = 0; i < count; ++i) {
    char name[128]; GLint size; GLenum type;
    glGetActiveUniform(p.id, GLuint(i), sizeof name, nullptr, &size, &type, name);
    if (!std::strncmp(name, "VC", 2)) p.vcCount = size;
    if (!std::strncmp(name, "PC", 2)) p.pcCount = size;
  }
  for (int b = 0; b < 256; ++b)
    if ((vs->booleanMask[b >> 5] | ps->booleanMask[b >> 5]) & (1u << (b & 31))) {
      GLint loc = glGetUniformLocation(p.id, ("B" + std::to_string(b)).c_str());
      if (loc >= 0) p.bools.push_back({b, loc});
    }
  int unit = 0;
  for (int t = 0; t < 32; ++t)
    if (ps->textureMask & (1u << t)) {
      std::string n = std::to_string(t);
      GLint loc = glGetUniformLocation(p.id, ("T" + n).c_str());
      if (loc >= 0) glUniform1i(loc, unit);
      GLint depth = glGetUniformLocation(p.id, ("nx_depth" + n).c_str());
      if (depth >= 0) glUniform1i(depth, 0);
      p.samplers.push_back({t, glGetUniformLocation(p.id, ("nx_size" + n).c_str())});
      ++unit;
    }
  if (compLut) {
    p.lutLoc = glGetUniformLocation(p.id, "nx_lut");
    GLint t15 = glGetUniformLocation(p.id, "T15");
    if (t15 >= 0 && p.lutLoc >= 0) { p.lutUnit = unit; glUniform1i(t15, unit); }
  }
  p.hdr.resize(p.samplers.size());
  for(size_t i=0;i<p.samplers.size();++i)if(hdrChannels&(1u<<i)){
    std::string n=std::to_string(p.samplers[i].first);
    p.hdr[i].gain=glGetUniformLocation(p.id,("nx_hdrScale"+n).c_str()); // LEVE_OK: first program link only
    p.hdr[i].bias=glGetUniformLocation(p.id,("nx_hdrBias"+n).c_str()); // LEVE_OK: first program link only
    p.hdr[i].active=p.hdr[i].gain>=0||p.hdr[i].bias>=0;
  }
  if (p.wideScale >= 0) glUniform1f(p.wideScale, 1.0f);
  for (auto [t, k] : vtfSlots) {
    std::string n = std::to_string(t);
    p.vtf.push_back({t, glGetUniformLocation(p.id, ("VT" + n).c_str()), glGetUniformLocation(p.id, ("VT" + n + "_p").c_str()), k});
  }
  // VC[i] em vc + i? (envio por faixa); conferido uma vez no link
  if (p.vc >= 0 && p.vcCount > 1) p.vcSeq = glGetUniformLocation(p.id, ("VC[" + std::to_string(p.vcCount - 1) + "]").c_str()) == p.vc + p.vcCount - 1 && glGetUniformLocation(p.id, "VC[1]") == p.vc + 1;
  if (p.pc >= 0 && p.pcCount > 1) p.pcSeq = glGetUniformLocation(p.id, ("PC[" + std::to_string(p.pcCount - 1) + "]").c_str()) == p.pc + p.pcCount - 1 && glGetUniformLocation(p.id, "PC[1]") == p.pc + 1;
  if (timeShaders) {
    const double took = Ms(linkStart, Clock::now());
    if (took >= 5 || timeAll) std::fprintf(stderr,"[nier-shader-time] program %016llx %016llx %.2f ms (texto %.1f mvp %.1f conversão %.1f ligação %.1f cpu %.3f)\n",
                                          (unsigned long long)vs->key, (unsigned long long)ps->key, took, Ms(linkStart, linkText), Ms(linkText, linkCull), Ms(linkCull, linkComp), Ms(linkComp, linkDone),
                                          timeAll ? (ThreadCpuNs() - linkCpu) / 1e6 : -1.0);
  }
  return &p;
}

// Keep the last host-order value for each compact register. Convert and compare
// one vec4 at a time so unchanged registers never touch a scratch bank.
void UploadConstants(GLint location, int count, const uint8_t* bank, const GuestShader* s,
                     ConstantCache& cache, bool sequential) {
  if (location < 0 || count <= 0) return;
  auto& last = cache.values;
  const size_t n = std::min(size_t(count), s->constMap.size());
  const bool fresh = last.size() != n * 4;
  const size_t literalStart = 256 - s->literals.size() / 4;
  if (fresh) {
    last.resize(n * 4);
    bool contiguous = n >= 32 && n <= literalStart;
    for (size_t i = 0; contiguous && i < n; ++i) contiguous = s->constMap[i] == i;
    cache.raw.resize(contiguous ? n * 16 : 0);
  }
  size_t first = n, end = 0;
  if (!cache.raw.empty()) {
    first = 0; end = n;
    if (!fresh) {
      auto same = [&](size_t reg, size_t bytes) {
        return std::memcmp(cache.raw.data() + reg * 16, bank + reg * 16, bytes) == 0;
      };
      // Bone palettes are dense. Skip groups of sixteen unchanged vec4s
      // before converting the remaining interval to host byte order.
      while (first + 16 <= n && same(first, 256)) first += 16;
      while (first < n && same(first, 16)) ++first;
      if (first == n) return;
      while (end >= first + 16 && same(end - 16, 256)) end -= 16;
      while (end > first && same(end - 1, 16)) --end;
    }
    std::memcpy(cache.raw.data() + first * 16, bank + first * 16, (end-first)*16);
    for (size_t i = first; i < end; ++i) {
#if defined(__aarch64__)
      vst1q_f32(last.data()+4*i, vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(bank + 16*i))));
#else
      for (unsigned c = 0; c < 4; ++c) last[4*i+c] = BEF(bank + 16*i + 4*c);
#endif
    }
  } else for (size_t i = 0; i < n; ++i) {
    const size_t reg = s->constMap[i];
    alignas(16) uint32_t words[4];
    if (reg >= literalStart) {
      std::memcpy(words, s->literals.data() + 4 * (reg - literalStart), sizeof(words));
    } else {
#if defined(__aarch64__)
      vst1q_u32(words, vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(bank + reg * 16))));
#else
      for (unsigned c = 0; c < 4; ++c) words[c] = BE32(bank + reg * 16 + c * 4);
#endif
    }
    float* cached = last.data() + i * 4;
    if (!fresh && std::memcmp(cached, words, sizeof(words)) == 0) continue;
    std::memcpy(cached, words, sizeof(words));
    first = std::min(first, i);
    end = i + 1;
  }
  if (first == n) return;
  if (!sequential) { first = 0; end = n; }
  g_vec4Sent += end - first;
  glUniform4fv(location + GLint(first), GLsizei(end - first), last.data() + 4 * first);
}

// ---- estados fixos
GLenum BlendFactor(uint32_t v) {
  static const GLenum m[] = {GL_ZERO, GL_ONE, GL_ONE, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA,
                             GL_ONE_MINUS_SRC_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA,
                             GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA,
                             GL_SRC_ALPHA_SATURATE};
  return v < 17 ? m[v] : GL_ONE;
}
GLenum BlendOp(uint32_t v) {
  static const GLenum m[] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_REVERSE_SUBTRACT};
  return v < 5 ? m[v] : GL_FUNC_ADD;
}
float g_vpScale = 1.0f;  // partículas em meia resolução: o viewport do jogo vai para o alvo de 1/2
void ApplyFixedState(const uint8_t* state, float extraScale) {
  float xs = std::fabs(BEF(Field(state, kViewport))), xo = BEF(Field(state, kViewport + 4));
  float ys = std::fabs(BEF(Field(state, kViewport + 8))), yo = BEF(Field(state, kViewport + 12));
  float zs = BEF(Field(state, kViewport + 16)), zo = BEF(Field(state, kViewport + 20));
  float s = Scale() * g_vpScale * extraScale;
  GLint vp[4] = {GLint(std::lround((xo - xs) * s)), GLint(std::lround((yo - ys) * s)), GLint(std::lround(2 * xs * s)), GLint(std::lround(2 * ys * s))};
  float n = zo, f = zo + zs;
  if (zs == 0 && zo == 0) { n = 0; f = 1; }
  float dr[2] = {std::clamp(n, 0.0f, 1.0f), std::clamp(f, 0.0f, 1.0f)};
  uint32_t blend = BE32(Field(state, kBlendControl));
  uint32_t depth = BE32(Field(state, kDepthControl)) & 0x76;  // habilita (2), escreve (4), função (bits 4-6)
  uint32_t mode = BE32(Field(state, kModeControl)) & 7;       // cull (2 bits) + frente CCW (bit 2)
  uint32_t mask = BE32(Field(state, 0x28DC)) & 15;            // RB_COLOR_MASK do alvo 0
  const bool v = g_gl.fixedValid;
  if (!v || std::memcmp(vp, g_gl.vp, sizeof vp)) { std::memcpy(g_gl.vp, vp, sizeof vp); glViewport(vp[0], vp[1], vp[2], vp[3]); }
  if (!v || dr[0] != g_gl.dr[0] || dr[1] != g_gl.dr[1]) { g_gl.dr[0] = dr[0]; g_gl.dr[1] = dr[1]; glDepthRangef(dr[0], dr[1]); }
  if (!v || blend != g_gl.blend) {
    g_gl.blend = blend;
    if (blend == 0x00010001) glDisable(GL_BLEND);
    else {
      glEnable(GL_BLEND);
      glBlendFuncSeparate(BlendFactor(blend & 31), BlendFactor((blend >> 8) & 31), BlendFactor((blend >> 16) & 31), BlendFactor((blend >> 24) & 31));
      glBlendEquationSeparate(BlendOp((blend >> 5) & 7), BlendOp((blend >> 21) & 7));
    }
  }
  if (!v || depth != g_gl.depth) {
    g_gl.depth = depth;
    uint32_t func = (depth >> 4) & 7;
    if (g_skipPrepass && func == 2) func = 3;  // sem pré-passe de profundidade: EQUAL vira LEQUAL
    if (depth & 2) { glEnable(GL_DEPTH_TEST); glDepthFunc(GL_NEVER + func); } else glDisable(GL_DEPTH_TEST);
    glDepthMask((depth & 4) ? GL_TRUE : GL_FALSE);
  }
  if (!v || mode != g_gl.mode) {
    g_gl.mode = mode;
    uint32_t cull = mode & 3;
    if (g_config.cull && (cull == 1 || cull == 2)) {
      glEnable(GL_CULL_FACE);
      glCullFace(cull == 1 ? GL_FRONT : GL_BACK);
      glFrontFace((mode & 4) ? GL_CCW : GL_CW);  // o VS inverte y: a ordem dos vértices na tela também inverte
    } else glDisable(GL_CULL_FACE);
  }
  if (!v || mask != g_gl.mask) { g_gl.mask = mask; glColorMask(mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, (mask >> 3) & 1); }
  g_gl.fixedValid = true;
}

// GL objects belong exclusively to the render thread. A serial identifies an
// immutable snapshot, not a guest address that the CPU can overwrite later.
struct CachedBuffer { GLuint id; size_t bytes; std::weak_ptr<const buffers::Payload> data; uint64_t used; };
std::unordered_map<uint64_t, CachedBuffer> g_bufferObjects;
size_t g_bufferObjectBytes = 0;
uint64_t g_bufferHits = 0, g_bufferUploads = 0, g_bufferUploadBytes = 0;
struct StreamSlot { GLuint vertex = 0, index = 0; };
std::array<StreamSlot, 3> g_streamSlots;
std::vector<uint8_t> g_streamVertices, g_streamIndices;
uint64_t g_streamUploads = 0, g_streamBytes = 0;
void InitStreamBuffers() {
  for (auto& slot : g_streamSlots) {
    glGenBuffers(1, &slot.vertex); glGenBuffers(1, &slot.index);
  }
}
void PrepareFrameStreams(Frame& frame) {
  if (ReferenceBuffers()) return;
  auto started = Clock::now();
  size_t vertexBytes = 0, indexBytes = 0;
  auto aligned = [](size_t size) { return (size + 15) & ~size_t(15); };
  // Freeze promotion decisions for the entire frame before any draw is issued.
  for (auto& c : frame.cmds) {
    if (c.kind != Kind::Draw || c.omitGroundMist) continue;
    c.residentInputs = 0;
    for (uint32_t i = 0; i < c.inputCount; ++i) {
      const auto& data = c.vertexData[i];
      if (data && data->cacheable.load(std::memory_order_relaxed)) c.residentInputs |= 1u << i;
      else {
        c.streamInputs[i] = vertexBytes;
        vertexBytes += aligned(data ? data->bytes.size() : size_t(c.vertexCount) * 16);
      }
    }
    c.residentIndices = c.indexData && c.indexData->cacheable.load(std::memory_order_relaxed);
    if (!c.residentIndices) { c.streamIndices = indexBytes; indexBytes += aligned(size_t(c.indexCount) * 2); }
  }
  g_streamVertices.resize(vertexBytes); g_streamIndices.resize(indexBytes);
  for (const auto& c : frame.cmds) {
    if (c.kind != Kind::Draw || c.omitGroundMist) continue;
    for (uint32_t i = 0; i < c.inputCount; ++i) if (!(c.residentInputs & (1u << i))) {
      const auto& data = c.vertexData[i];
      std::memcpy(g_streamVertices.data() + c.streamInputs[i], data ? data->bytes.data() : frame.blob.data() + c.inputs[i],
                  data ? data->bytes.size() : size_t(c.vertexCount) * 16);
    }
    if (!c.residentIndices) std::memcpy(g_streamIndices.data() + c.streamIndices,
      c.indexData ? c.indexData->bytes.data() : frame.blob.data() + c.indices, size_t(c.indexCount) * 2);
  }
  auto& slot = g_streamSlots[g_frames.load() % g_streamSlots.size()];
  // One orphan+upload per nonempty VBO/IBO, BEFORE the first draw of this frame.
  // Never update an in-flight backing store with glBufferSubData on Mali-450.
  if (vertexBytes) {
    glBindBuffer(GL_ARRAY_BUFFER, slot.vertex);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertexBytes), g_streamVertices.data(), GL_STREAM_DRAW);
    ++g_streamUploads; g_streamBytes += vertexBytes;
  }
  if (indexBytes) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, slot.index);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indexBytes), g_streamIndices.data(), GL_STREAM_DRAW);
    ++g_streamUploads; g_streamBytes += indexBytes;
  }
  g_pBuffers += Ms(started, Clock::now()); // include CPU staging AND both uploads in the budget
}
void BindSnapshot(GLenum target, const buffers::Ref& data) {
  auto it = g_bufferObjects.find(data->serial);
  if (it == g_bufferObjects.end()) {
    GLuint id; glGenBuffers(1, &id); glBindBuffer(target, id);
    glBufferData(target, GLsizeiptr(data->bytes.size()), data->bytes.data(), GL_STATIC_DRAW);
    it = g_bufferObjects.emplace(data->serial, CachedBuffer{id, data->bytes.size(), data, g_frames.load()}).first;
    g_bufferObjectBytes += data->bytes.size(); ++g_bufferUploads; g_bufferUploadBytes += data->bytes.size();
  } else { glBindBuffer(target, it->second.id); ++g_bufferHits; }
  it->second.used = g_frames.load();
}
void TrimBufferObjects(bool all = false) {
  for (auto it = g_bufferObjects.begin(); it != g_bufferObjects.end();) {
    if (all || (it->second.data.expired() && g_frames.load() - it->second.used >= 3)) {
      glDeleteBuffers(1, &it->second.id); g_bufferObjectBytes -= it->second.bytes;
      it = g_bufferObjects.erase(it);
    } else ++it;
  }
  // Evict only between frames: no attribute in an unfinished draw loses its VBO.
  if (g_bufferObjectBytes > (64u << 20)) {
    std::vector<std::pair<uint64_t, uint64_t>> order;
    for (auto& [key, value] : g_bufferObjects) order.push_back({value.used, key});
    std::sort(order.begin(), order.end());
    for (auto [age, key] : order) {
      if (g_bufferObjectBytes <= (64u << 20)) break;
      auto it = g_bufferObjects.find(key);
      glDeleteBuffers(1, &it->second.id); g_bufferObjectBytes -= it->second.bytes; g_bufferObjects.erase(it);
    }
  }
}

bool g_bufferAuditReference = false; // render-thread-only diagnostic
// Paleta de ossos para o VS: lê a textura float4 1024x1 (fmt 38) da memória do guest e envia só a janela de
// texels [4*osso_min, 4*osso_max+4) que o desenho usa (ossos = atributo inteiro 8_8_8_8 do VS).
// Bone indices, their compact palette and rest-pose bounds share the lifetime
// of the immutable source buffer. Only the render thread builds this metadata.
using BoneRemap = buffers::BoneData;
BoneRemap& BoneDataFor(const buffers::Ref& data) {
  if (!data->boneData) data->boneData = std::make_shared<BoneRemap>();
  return *data->boneData;
}
buffers::Ref g_drawRemap[kMaxInputs];                 // por desenho: payload remapeado a ligar no lugar do original
const BoneRemap* BoneRemapFor(const buffers::Ref& data, uint32_t vertexCount) {
  if (!data || data->layout.type != GL_UNSIGNED_BYTE || data->layout.components != 4 || data->layout.normalized) return nullptr;
  auto& r = BoneDataFor(data);
  if (r.payload) return &r;
  bool used[256] = {};
  size_t n = std::min<size_t>(size_t(vertexCount) * 4, data->bytes.size());
  for (size_t i = 0; i < n; ++i) used[data->bytes[i]] = true;
  for (int b = 0; b < 256; ++b) if (used[b]) { r.slotOf[b] = uint8_t(r.bones.size()); r.bones.push_back(b); }
  auto pl = std::make_shared<buffers::Payload>();
  pl->serial = data->serial ^ 0x426F6E65A5A5A5A5ull; pl->sample = data->sample; pl->input = data->input; pl->endian = data->endian;
  pl->count = data->count; pl->layout = data->layout; pl->raw = data->raw; pl->bytes = data->bytes;
  pl->cacheable.store(true);
  for (size_t i = 0; i < pl->bytes.size(); ++i) pl->bytes[i] = r.slotOf[pl->bytes[i]];
  r.payload = pl;
  return &r;
}
// Derived vertices live with the immutable snapshot. Render and skinning
// threads may request the same mesh concurrently.
std::atomic<uint64_t> g_convNs{0}, g_convMisses{0}, g_convVertices{0};  // perfil: conversões float4 que erraram o cache
std::shared_ptr<const std::vector<float>> FloatsFor(const buffers::Ref& data, uint32_t count) {
  if (!data || count > data->count) return nullptr;
  std::call_once(data->floatOnce, [&] {
    const auto start = Clock::now();
    auto values = std::make_shared<std::vector<float>>(size_t(data->count) * 4);
    if (!ConvertInput(data->input, data->raw.data(), data->endian, 0, data->count, values->data())) return;
    data->floats = std::move(values);
    g_convNs += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
    ++g_convMisses;
    g_convVertices += data->count;
  });
  return data->floats;
}
// VBOs transitórios para os streams deformados (anel por quadro × atributo)
GLuint g_transient[3][kMaxInputs] = {};
const std::vector<float>* g_skinOut[kMaxInputs] = {};
const std::vector<int8_t>* g_skinPacked[kMaxInputs] = {};  // C1-K3: direção empacotada (byte normalizado x4) deste desenho  // stream deformado deste desenho (dono: o job do worker)
// C1-H4: skinning na CPU começa NA CAPTURA (thread do jogo): ao gravar o desenho, a paleta é copiada naquele instante
// e o job vai para um pool de NIER_SKIN_THREADS (padrão 2) threads; malha+paleta iguais no mesmo quadro (mapa de sombra,
// passe reduzido, passe principal) reaproveitam o mesmo job. A thread GL só encontra pronto e envia o VBO.
Frame* g_palFrame = nullptr;  // quadro em reprodução (só a thread de desenho)
const uint8_t* PaletteAt(const Cmd& c, uint32_t address, uint32_t size) {
  Frame* f = g_palFrame;
  if (!f || c.pal < 0 || size_t(c.pal) >= f->pals.size()) return Physical(address, size);
  PalSnap& s = f->pals[size_t(c.pal)];
  if (PalProbe() && !s.seen) {
    s.seen = true;
    if (const uint8_t* now = Physical(s.base, s.bytes)) { ++g_palTotal; if (s.endHash != s.recHash) ++g_palEnd; if (PalHash(now, s.bytes) != s.recHash) ++g_palReplay; }
  }
  const uint32_t a = PhysicalOf(address);
  if (!PalSnapMode() || a < s.base || uint64_t(a) + size > uint64_t(s.base) + s.bytes) return Physical(address, size);
  if (t_recPages) Physical(address, size);  // o banco de replay ainda precisa da página
  return f->blob.data() + s.at + (a - s.base);
}
struct SkinJob {
  Cmd cmd;                     // cópia do comando (refs dos vértices)
  int kind = 0;                // 1 = paleta em textura (VTF), 2 = paleta em constantes (VC)
  std::vector<uint8_t> pal;    // cópia da paleta no instante da captura (VTF: textura 1D float4; VC: banco de 256 vec4)
  uint32_t palWidth = 0, palEndian = 0;
  int relBase = 0, relBones = 0;
  std::vector<std::pair<int, std::vector<float>>> outs; size_t nOuts = 0;
  std::vector<std::vector<int8_t>> packed;  // C1-K3: direções (normal/tangente) em byte normalizado x4 (outs[k] fica vazio)
  double ms = 0; uint32_t vertices = 0; bool ok = false;
  std::atomic<bool> done{false};
  std::vector<bool> points;  // por saída: posição (true) ou direção (false)
  std::vector<float>& Out(int input, size_t floats) {
    if (nOuts == outs.size()) outs.emplace_back();
    auto& o = outs[nOuts++]; o.first = input; o.second.resize(floats); return o.second;
  }
};
bool g_transientUsed[kMaxInputs] = {};
uint64_t g_skinnedVertices = 0, g_skinnedDraws = 0;
uint64_t g_relDraws = 0, g_relVertices = 0, g_relIndices = 0;  // desenhos com VS de constante relativa (VC[k + addr]): índice dinâmico de uniforme
double g_skinMs = 0, g_skinWaitMs = 0;
// Entradas do skinning: índices (fmt 6 inteiro), pesos (fmt 6 normalizado com soma ≈ 1), posições (57/38), direções
// (16/7/17). Devolve skinConst = (idx<<8 | w) + 1 para a variante do programa, ou 0.
// Detecção na thread GL sem tocar o cache de conversões (só o worker usa): converte só o 1º vértice.
bool FirstVertex(const buffers::Ref& data, float out[4]) {
  if (!data) return false;
  return ConvertInput(data->input, data->raw.data(), data->endian, 0, 1, out);
}
int SkinInputs(const Cmd& c, int& idxIn, int& wIn, std::vector<int>* posIn, std::vector<int>* dirIn, bool anyPath = false) {
  idxIn = -1; wIn = -1;
  if (!c.vs || !c.vs->textureMask || (!CpuSkin() && !anyPath)) return 0;
  for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
    const auto& in = c.vs->inputs[i];
    if (in.format == 6 && in.isInteger) { if (idxIn < 0) idxIn = int(i); }
    else if (in.format == 6 && !in.isInteger) {
      float v[4]; if (wIn < 0 && c.vertexCount && FirstVertex(c.vertexData[i], v)) { float sum = v[0] + v[1] + v[2] + v[3]; if (std::fabs(sum - 1.0f) < 0.03f) wIn = int(i); }
    } else if (in.format == 57 || in.format == 38) { if (posIn) posIn->push_back(int(i)); }
    else if (in.format == 16 || in.format == 7 || in.format == 17) { if (dirIn) dirIn->push_back(int(i)); }
  }
  if (idxIn < 0 || wIn < 0) return 0;
  return ((idxIn << 8) | wIn) + 1;
}
bool CpuSkinCompute(SkinJob& j) {
  const Cmd& c = j.cmd;
  int idxIn = -1, wIn = -1; std::vector<int> posIn, dirIn;
  if (!SkinInputs(c, idxIn, wIn, &posIn, &dirIn) || posIn.empty()) return false;
  struct { uint32_t width, endian; } t{j.palWidth, j.palEndian};
  const uint8_t* pal = j.pal.data();
  auto idx = FloatsFor(c.vertexData[idxIn], c.vertexCount);
  auto wgt = FloatsFor(c.vertexData[wIn], c.vertexCount);
  if (!idx || !wgt) return false;
  auto t0 = Clock::now();
  // matrizes 3x4 dos ossos usados (linha c = texel 4b+c, bytes 8in32)
  thread_local std::vector<float> rows; rows.assign(size_t(t.width) * 4, 0.0f);
  thread_local std::vector<uint8_t> have; have.assign(256, 0);
  const uint32_t n = c.vertexCount;
  for (uint32_t v = 0; v < n * 4; ++v) { int b = int((*idx)[v]); if (b >= 0 && b < 256 && !have[b]) { have[b] = 1; for (int k = 0; k < 12 && (4 * b + 2) < int(t.width); ++k) { uint8_t e[4]; std::memcpy(e, pal + (4 * b) * 16 + 4 * k, 4); xenos::Swap(e, 4, t.endian); std::memcpy(&rows[size_t(4 * b) * 4 + k], e, 4); } } }
  // Uma mistura de matriz por vértice (Σ w_b M_b, 3 linhas) aplicada a todos os streams (posição com w=1, direções
  // com w=0). Vetores de 4 floats do GCC: NEON no A53, SSE no PC.
  typedef float v4f __attribute__((vector_size(16)));
  std::vector<std::shared_ptr<const std::vector<float>>> srcs; std::vector<int> outs; std::vector<bool> points;
  for (int i : posIn) { auto src = FloatsFor(c.vertexData[i], n); if (!src) return false; srcs.push_back(src); outs.push_back(i); points.push_back(true); }
  for (int i : dirIn) { auto src = FloatsFor(c.vertexData[i], n); if (!src) continue; srcs.push_back(src); outs.push_back(i); points.push_back(false); }
  std::vector<float*> dst; for (int i : outs) dst.push_back(j.Out(i, size_t(n) * 4).data());
  j.points = points;
  const float* W = wgt->data(); const float* I = idx->data();
  // colunas da 3x4 de cada osso (lane 3 = 0): saída = C0*x + C1*y + C2*z (+ C3 se ponto), 4 FMAs, sem soma horizontal
  thread_local v4f cols[256][4];
  for (int b = 0; b < 256; ++b) if (have[b] && (4 * b + 2) < int(t.width)) { const float* m = &rows[size_t(4 * b) * 4]; for (int k = 0; k < 4; ++k) cols[b][k] = v4f{m[k], m[4 + k], m[8 + k], 0.0f}; }
  else if (have[b]) for (int k = 0; k < 4; ++k) cols[b][k] = v4f{0, 0, 0, 0};
  const size_t ns = srcs.size(); const float* sp[kMaxInputs]; bool pt[kMaxInputs];
  for (size_t sIdx = 0; sIdx < ns; ++sIdx) { sp[sIdx] = srcs[sIdx]->data(); pt[sIdx] = points[sIdx]; }
  for (uint32_t v = 0; v < n; ++v) {
    v4f C0 = {0, 0, 0, 0}, C1 = C0, C2 = C0, C3 = C0;
    for (int k = 0; k < 4; ++k) {
      float w = W[size_t(v) * 4 + k]; if (w == 0.0f) continue;
      int b = int(I[size_t(v) * 4 + k]); if (b < 0 || b > 255) continue;
      const v4f* m = cols[b];
      C0 += w * m[0]; C1 += w * m[1]; C2 += w * m[2]; C3 += w * m[3];
    }
    for (size_t sIdx = 0; sIdx < ns; ++sIdx) {
      const float* q = sp[sIdx] + size_t(v) * 4;
      v4f o = C0 * q[0] + C1 * q[1] + C2 * q[2];
      if (pt[sIdx]) o += C3;
      o[3] = q[3];
      std::memcpy(dst[sIdx] + size_t(v) * 4, &o, 16);
    }
  }
  (void)t0; j.vertices = n;
  if (DiagOsso() && !outs.empty()) {  // diagnóstico: caixa da posição antes/depois (1ª vez por malha)
    thread_local std::set<std::pair<uint64_t, uint32_t>> seen;
    if (seen.insert({c.vs->key, n}).second && seen.size() < 200) {
      float lo[2][3] = {{1e30f, 1e30f, 1e30f}, {1e30f, 1e30f, 1e30f}}, hi[2][3] = {{-1e30f, -1e30f, -1e30f}, {-1e30f, -1e30f, -1e30f}};
      int maxBone = 0;
      for (uint32_t v = 0; v < n; ++v) {
        for (int a = 0; a < 3; ++a) {
          float in = (*srcs[0])[size_t(v) * 4 + a], out = dst[0][size_t(v) * 4 + a];
          lo[0][a] = std::min(lo[0][a], in); hi[0][a] = std::max(hi[0][a], in); lo[1][a] = std::min(lo[1][a], out); hi[1][a] = std::max(hi[1][a], out);
        }
        for (int k = 0; k < 4; ++k) if (W[size_t(v) * 4 + k] != 0.0f) maxBone = std::max(maxBone, int(I[size_t(v) * 4 + k]));
      }
      const float* m0 = &rows[0];
      std::fprintf(stderr, "[nier-osso-caixa] vs %016llX vtx %u maxOsso %d antes (%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f) depois (%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f) osso0 (%.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g | %.3g %.3g %.3g %.3g)\n",
                   (unsigned long long)c.vs->key, n, maxBone, lo[0][0], lo[0][1], lo[0][2], hi[0][0], hi[0][1], hi[0][2], lo[1][0], lo[1][1], lo[1][2], hi[1][0], hi[1][1], hi[1][2],
                   m0[0], m0[1], m0[2], m0[3], m0[4], m0[5], m0[6], m0[7], m0[8], m0[9], m0[10], m0[11]);
    }
  }
  return true;
}
// C1-G8: entradas do skinning de paleta em constantes. Índices = fmt 6 inteiro; pesos = fmt 6 normalizado com soma ≈ 1
// (obrigatório se o VS mistura mais de um osso); posições 57/38; direções 16/7/17.
bool RelSkinInputs(const Cmd& c, const RelSkinInfo& ri, int& idxIn, int& wIn, std::vector<int>& posIn, std::vector<int>& dirIn) {
  idxIn = -1; wIn = -1; posIn.clear(); dirIn.clear();
  if (!ri.ok) return false;
  for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
    const auto& in = c.vs->inputs[i];
    float v[4];
    if (!c.vertexCount || !FirstVertex(c.vertexData[i], v)) continue;
    if (in.format == 6 && in.isInteger) { if (idxIn < 0) idxIn = int(i); }
    else if (in.format == 6) { if (wIn < 0) { float sum = v[0] + v[1] + v[2] + v[3]; if (std::fabs(sum - 1.0f) < 0.03f) wIn = int(i); } }
    else if (in.format == 57 || in.format == 38) posIn.push_back(int(i));
    else if (in.format == 16 || in.format == 7 || in.format == 17) dirIn.push_back(int(i));
  }
  return idxIn >= 0 && !posIn.empty() && (ri.bones == 1 || wIn >= 0);
}
bool RelSkinCompute(SkinJob& j) {
  const Cmd& c = j.cmd; const uint8_t* bank = j.pal.data();
  RelSkinInfo ri; ri.ok = true; ri.base = j.relBase; ri.bones = j.relBones;
  int idxIn, wIn; std::vector<int> posIn, dirIn;
  if (!RelSkinInputs(c, ri, idxIn, wIn, posIn, dirIn)) return false;
  auto t0 = Clock::now();
  typedef float v4f __attribute__((vector_size(16)));
  const uint32_t n = c.vertexCount;
  auto Ip = FloatsFor(c.vertexData[idxIn], n), Wp = wIn >= 0 ? FloatsFor(c.vertexData[wIn], n) : nullptr;
  if (!Ip || (wIn >= 0 && !Wp)) return false;
  const float* I = Ip->data(); const float* W = Wp ? Wp->data() : nullptr;
  // linhas dos ossos (constante B + 3b + k, big-endian), lidas uma vez por osso usado
  thread_local v4f rows[256][3]; thread_local uint8_t have[256];
  std::memset(have, 0, sizeof have);
  auto bone = [&](int b) -> const v4f* {
    if (!have[b]) {
      have[b] = 1;
      for (int k = 0; k < 3; ++k) { int reg = std::clamp(ri.base + 3 * b + k, 0, 255); for (int e = 0; e < 4; ++e) rows[b][k][e] = BEF(bank + reg * 16 + 4 * e); }
    }
    return rows[b];
  };
  std::vector<std::shared_ptr<const std::vector<float>>> holders; std::vector<const float*> srcs; std::vector<int> outs; std::vector<bool> points;
  for (int i : posIn) { auto h = FloatsFor(c.vertexData[i], n); if (!h) return false; holders.push_back(h); srcs.push_back(h->data()); outs.push_back(i); points.push_back(true); }
  for (int i : dirIn) { auto h = FloatsFor(c.vertexData[i], n); if (!h) continue; holders.push_back(h); srcs.push_back(h->data()); outs.push_back(i); points.push_back(false); }
  std::vector<float*> dst; for (int i : outs) dst.push_back(j.Out(i, size_t(n) * 4).data());
  j.points = points;
  // colunas por osso (ver CpuSkinCompute): 4 FMAs por stream, sem soma horizontal
  thread_local v4f cols[256][4]; thread_local uint8_t haveCols[256];
  std::memset(haveCols, 0, sizeof haveCols);
  auto boneCols = [&](int b) -> const v4f* {
    if (!haveCols[b]) { haveCols[b] = 1; const v4f* m = bone(b); for (int k = 0; k < 4; ++k) cols[b][k] = v4f{m[0][k], m[1][k], m[2][k], 0.0f}; }
    return cols[b];
  };
  const size_t ns = srcs.size(); bool pt[kMaxInputs];
  for (size_t sIdx = 0; sIdx < ns; ++sIdx) pt[sIdx] = points[sIdx];
  for (uint32_t v = 0; v < n; ++v) {
    v4f C0 = {0, 0, 0, 0}, C1 = C0, C2 = C0, C3 = C0; float wsum = 0;
    for (int k = 0; k < ri.bones; ++k) {
      float w = W ? W[size_t(v) * 4 + k] : 1.0f; if (w == 0.0f) continue;
      int b = int(I[size_t(v) * 4 + k]); if (b < 0 || b > 255) continue;
      const v4f* m = boneCols(b);
      C0 += w * m[0]; C1 += w * m[1]; C2 += w * m[2]; C3 += w * m[3]; wsum += w;
    }
    if (wsum > 0.0f && wsum != 1.0f) { float iw = 1.0f / wsum; C0 *= iw; C1 *= iw; C2 *= iw; C3 *= iw; }
    for (size_t sIdx = 0; sIdx < ns; ++sIdx) {
      const float* q = srcs[sIdx] + size_t(v) * 4;
      v4f o = C0 * q[0] + C1 * q[1] + C2 * q[2];
      if (pt[sIdx]) o += C3;
      o[3] = q[3];
      std::memcpy(dst[sIdx] + size_t(v) * 4, &o, 16);
    }
  }
  (void)t0; j.vertices = n;
  return true;
}
// Pool de threads do skinning
std::mutex g_skinMx; std::condition_variable g_skinCv, g_skinDoneCv;
std::deque<std::shared_ptr<SkinJob>> g_skinQueue;
// C1-K3: direções do skinning vão como byte normalizado x4 (4 B em vez de 16 B por vértice): menos envio e menos
// banda de vértice na GP. NIER_SKIN_FLOAT_DIR=1 volta ao float4.
void PackSkinDirections(SkinJob& j, const std::vector<bool>& points) {
  static bool off = std::getenv("NIER_SKIN_FLOAT_DIR") != nullptr;
  j.packed.resize(j.nOuts);
  for (size_t k = 0; k < j.nOuts; ++k) {
    j.packed[k].clear();
    if (off || k >= points.size() || points[k]) continue;
    const auto& f = j.outs[k].second;
    auto& b = j.packed[k]; b.resize(f.size());
    for (size_t e = 0; e < f.size(); ++e) { float v = std::clamp(f[e], -1.0f, 1.0f) * 127.0f; b[e] = int8_t(v < 0 ? v - 0.5f : v + 0.5f); }
  }
}
void SkinWorker() {
  // prioridade abaixo da thread GL e do jogo (NIER_SKIN_NICE, padrão 5): a thread GL não pode perder núcleo para o skin
  static int nice = std::getenv("NIER_SKIN_NICE") ? std::atoi(std::getenv("NIER_SKIN_NICE")) : 5;
  setpriority(PRIO_PROCESS, pid_t(syscall(SYS_gettid)), nice);
  for (;;) {
    std::shared_ptr<SkinJob> j;
    {
      std::unique_lock<std::mutex> lk(g_skinMx);
      g_skinCv.wait(lk, [] { return !g_skinQueue.empty(); });
      j = std::move(g_skinQueue.front()); g_skinQueue.pop_front();
    }
    auto t0 = Clock::now();
    j->ok = j->kind == 1 ? CpuSkinCompute(*j) : RelSkinCompute(*j);
    if (j->ok) PackSkinDirections(*j, j->points);
    j->ms = Ms(t0, Clock::now());
    { std::lock_guard<std::mutex> lk(g_skinMx); j->done.store(true, std::memory_order_release); }
    g_skinDoneCv.notify_all();
  }
}
void WaitSkinJob(SkinJob& j) {
  if (j.done.load(std::memory_order_acquire)) return;
  auto t0 = Clock::now();
  std::unique_lock<std::mutex> lk(g_skinMx);
  g_skinDoneCv.wait(lk, [&] { return j.done.load(std::memory_order_acquire); });
  g_skinWaitMs += Ms(t0, Clock::now());
}
// No desenho (thread GL): liga os streams deformados do job deste comando (idempotente).
void ConsumeSkinJob(const Frame& f, const Cmd& c) {
  if (c.skinJob < 0 || size_t(c.skinJob) >= f.skinJobs.size()) return;
  SkinJob& j = *f.skinJobs[size_t(c.skinJob)];
  WaitSkinJob(j);
  if (!j.ok) return;
  for (size_t k = 0; k < j.nOuts; ++k) {
    g_skinOut[j.outs[k].first] = &j.outs[k].second; g_transientUsed[j.outs[k].first] = true;
    g_skinPacked[j.outs[k].first] = (k < j.packed.size() && !j.packed[k].empty()) ? &j.packed[k] : nullptr;
  }
  if (j.vertices) { g_skinMs += j.ms; g_skinnedVertices += j.vertices; ++g_skinnedDraws; j.vertices = 0; }
}
void UploadVertexTextures(const Frame& f, const Cmd& c, Program& p, const uint8_t* state) {
  for (auto& r : g_drawRemap) r.reset();
  for (auto& u : g_transientUsed) u = false;
  if (CpuSkin()) {
    ConsumeSkinJob(f, c);  // sem job (ossos/pesos não reconhecidos): identidade em ALU, vértice sem deformar
    return;
  }
  // 1) remapeamento compacto (ossos únicos da malha cabem em k/4 slots)
  if (p.vtf.size() == 1) {
    const auto& vt = p.vtf[0];
    for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
      const auto& in = c.vs->inputs[i];
      if (in.format != 6 || !in.isInteger) continue;
      const BoneRemap* rm = BoneRemapFor(c.vertexData[i], c.vertexCount);
      if (!rm) break;
      int nb = int(rm->bones.size());
      if (GlProfile()) { static std::set<uint64_t> seen; if (seen.insert(c.vertexData[i]->serial).second) std::fprintf(stderr, "[nier-perfil] malha com ossos: %d únicos (%s em %d texels)\n", nb, 4 * nb <= vt.k ? "cabem" : "NÃO cabem", vt.k); }
      if (4 * nb > vt.k) break;  // não cabe: cai na janela min..max abaixo
      const uint8_t* fetch = Field(state, kFetchConstants + 24 * vt.slot);
      auto t = xenos::DecodeFetch(fetch);
      if (t.format != xenos::k32323232Float || t.height != 1 || t.tiled) break;
      static std::vector<float> vals; vals.resize(size_t(nb) * 16);
      bool ok = true;
      for (int j = 0; j < nb && ok; ++j) {
        const uint8_t* src = PaletteAt(c, t.base + uint32_t(rm->bones[j]) * 64, 64);
        if (!src) { ok = false; break; }
        for (int k = 0; k < 16; ++k) { uint8_t e[4]; std::memcpy(e, src + 4 * k, 4); xenos::Swap(e, 4, t.endian); std::memcpy(&vals[size_t(j) * 16 + k], e, 4); }
      }
      if (!ok) break;
      if (vt.loc >= 0) { g_vtVec4Sent += uint64_t(nb) * 4; glUniform4fv(vt.loc, nb * 4, vals.data()); }
      if (vt.params >= 0) glUniform2f(vt.params, float(t.width), 0.0f);
      g_drawRemap[i] = rm->payload;
      return;
    }
  }
  int bmin = 0, bmax = -1;
  for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
    const auto& in = c.vs->inputs[i];
    if (in.format != 6 || !in.isInteger) continue;
    int lo = 1 << 30, hi = -1;
    auto* meta = c.vertexData[i] ? &BoneDataFor(c.vertexData[i]) : nullptr;
    if (meta && meta->rangeReady) { lo = meta->minimum; hi = meta->maximum; }
    else {
      const float* v = nullptr; static std::vector<float> tmp;
      if (c.vertexData[i]) {
        tmp.resize(size_t(c.vertexCount) * 4);
        ConvertInput(c.vertexData[i]->input, c.vertexData[i]->raw.data(), c.vertexData[i]->endian, 0, c.vertexCount, tmp.data());
        v = tmp.data();
      } else if (c.inputs[i] != 0) v = reinterpret_cast<const float*>(f.blob.data() + c.inputs[i]);
      if (!v) continue;
      for (size_t k = 0, n = size_t(c.vertexCount) * 4; k < n; ++k) { int b = int(v[k]); lo = std::min(lo, b); hi = std::max(hi, b); }
      if (meta) { meta->minimum = lo; meta->maximum = hi; meta->rangeReady = true; }
    }
    if (hi < 0) continue;
    if (bmax < 0) { bmin = lo; bmax = hi; } else { bmin = std::min(bmin, lo); bmax = std::max(bmax, hi); }
  }
  for (const auto& vt : p.vtf) {
    const uint8_t* fetch = Field(state, kFetchConstants + 24 * vt.slot);
    auto t = xenos::DecodeFetch(fetch);
    static std::map<uint32_t, bool> warned;
    if (t.format != xenos::k32323232Float || t.height != 1 || t.tiled) {
      if (!warned[t.format]) { warned[t.format] = true; std::fprintf(stderr, "[nier-gl] textura no VS fmt %u %ux%u tiled %d: só float4 1024x1 linear é emulada\n", t.format, t.width, t.height, int(t.tiled)); }
      if (vt.params >= 0) glUniform2f(vt.params, float(t.width), 0.0f);
      continue;
    }
    int base = bmax >= 0 ? std::clamp(4 * bmin, 0, int(t.width)) : 0;
    int n = bmax >= 0 ? std::min(vt.k, std::max(0, 4 * (bmax - bmin + 1))) : std::min(vt.k, int(t.width));
    n = std::min(n, int(t.width) - base);
    if (bmax >= 0 && 4 * (bmax - bmin + 1) > vt.k) { static bool once = false; if (!once) { once = true; std::fprintf(stderr, "[nier-gl] textura no VS: %d ossos não cabem em %d texels\n", bmax - bmin + 1, vt.k); } }
    const uint8_t* src = PaletteAt(c, t.base + uint32_t(base) * 16, uint32_t(n) * 16);
    if (!src || n <= 0) continue;
    static std::vector<float> vals; vals.resize(size_t(n) * 4);
    for (int k = 0; k < n * 4; ++k) {
      uint8_t e[4]; std::memcpy(e, src + 4 * k, 4); xenos::Swap(e, 4, t.endian);
      std::memcpy(&vals[k], e, 4);
    }
    if (vt.loc >= 0) { g_vtVec4Sent += uint64_t(n); glUniform4fv(vt.loc, n, vals.data()); }
    if (vt.params >= 0) glUniform2f(vt.params, float(t.width), float(base));
  }
}
// Descarte no CPU: AABB do VBO de posição (1x por serial) × MVP do desenho (constantes do estado). Fora do
// frustum (os 8 cantos atrás do mesmo plano) ou < 2 px na tela (todos os cantos à frente) = não desenha.
uint64_t g_lodHist[8] = {}, g_lodCulledIdx = 0;
std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> g_vtxByVs; std::unordered_map<uint64_t, int> g_vtxOps;
const buffers::Bounds& BoundsFor(const buffers::Ref& data) {
  auto& bounds = data->bounds;
  if (bounds.ready) return bounds;
  bounds.ready = true;
  if (!data->count) return bounds;
  static std::vector<float> scratch;  // render thread only
  scratch.resize(size_t(data->count) * 4);
  if (!ConvertInput(data->input,data->raw.data(),data->endian,0,data->count,scratch.data())) return bounds;
  for (unsigned axis=0;axis<3;++axis) { bounds.lo[axis]=1e30f; bounds.hi[axis]=-1e30f; }
  for (uint32_t v=0;v<data->count;++v) for (unsigned axis=0;axis<3;++axis) {
    const float value=scratch[4*v+axis];
    bounds.lo[axis]=std::min(bounds.lo[axis],value);
    bounds.hi[axis]=std::max(bounds.hi[axis],value);
  }
  bounds.valid=true;
  for(unsigned axis=0;axis<3;++axis)
    bounds.valid &= std::isfinite(bounds.lo[axis]) && std::isfinite(bounds.hi[axis]);
  return bounds;
}
// Caixa e linhas de recorte do desenho: clip = m * caixa. Instanciado: união das caixas já no mundo.
bool DrawClipBox(const Frame& f, const Cmd& c, const CullInfo& cull, float m[4][4], float lo[3], float hi[3]) {
  const int pi = cull.posInput;
  if (pi < 0 || uint32_t(pi) >= c.inputCount || !c.vertexData[pi]) return false;
  const auto& a = BoundsFor(c.vertexData[pi]);
  if (!a.valid) return false;
  const uint8_t* state = f.blob.data() + c.state;
  const size_t literals = c.vs->literals.size() / 4;
  auto row = [&](int k, float out[4]) {
    if (k < 0 || size_t(k) >= c.vs->constMap.size()) return false;
    const size_t reg = c.vs->constMap[size_t(k)];
    if (reg >= 256 - literals) return false;
    for (int cc = 0; cc < 4; ++cc) out[cc] = BEF(Field(state, uint32_t(kVertexConstants + reg * 16 + 4 * size_t(cc))));
    return true;
  };
  float v[4][4];
  for (int r = 0; r < 4; ++r) if (!row(cull.row[r], v[r])) return false;
  for (int k = 0; k < 3; ++k) { lo[k] = a.lo[k]; hi[k] = a.hi[k]; }
  if (cull.ok) { std::memcpy(m, v, sizeof v); return true; }
  if (cull.world[0] >= 0) {
    float w[4][4];
    for (int r = 0; r < 4; ++r) if (!row(cull.world[r], w[r])) return false;
    for (int r = 0; r < 4; ++r) for (int q = 0; q < 4; ++q) m[r][q] = v[r][0] * w[0][q] + v[r][1] * w[1][q] + v[r][2] * w[2][q] + v[r][3] * w[3][q];
    return true;
  }
  if (cull.idxInput < 0 || uint32_t(cull.idxInput) >= c.inputCount || !c.vertexData[cull.idxInput]) return false;
  const auto& ib = BoundsFor(c.vertexData[cull.idxInput]);
  if (!ib.valid || ib.lo[0] < 0 || ib.hi[0] > 84) return false;
  for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
  for (int i = int(ib.lo[0]); i <= int(ib.hi[0]); ++i)
    for (int k = 0; k < 3; ++k) {
      float w[4]; if (!row(cull.relBase + 3 * i + k, w)) return false;
      float mid = w[3], ext = 0;
      for (int q = 0; q < 3; ++q) { mid += w[q] * 0.5f * (a.lo[q] + a.hi[q]); ext += std::fabs(w[q]) * 0.5f * (a.hi[q] - a.lo[q]); }
      lo[k] = std::min(lo[k], mid - ext); hi[k] = std::max(hi[k], mid + ext);
    }
  for (int k = 0; k < 3; ++k) if (!std::isfinite(lo[k]) || !std::isfinite(hi[k])) return false;
  std::memcpy(m, v, sizeof v);
  return true;
}
bool CullDraw(const Frame& f, const Cmd& c) {
  static bool off = std::getenv("NIER_NO_CULL_AABB") != nullptr;
  if (off || !c.vs || !c.ps) return false;
  const CullInfo& cull = CullInfoFor(*c.vs);
  if (!cull.ok && !cull.ext) {
    ++g_cullNoPattern;
    if (DiagOsso()) { static std::map<uint64_t, uint64_t> miss; static uint64_t n = 0; miss[c.vs->key] += c.indexCount;
      if (++n % 20000 == 0) { std::vector<std::pair<uint64_t, uint64_t>> v(miss.begin(), miss.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
        std::string t; char b[64]; for (size_t i = 0; i < v.size() && i < 8; ++i) { std::snprintf(b, sizeof b, " %016llX:%llu", (unsigned long long)v[i].first, (unsigned long long)v[i].second); t += b; }
        std::fprintf(stderr, "[nier-lod] VS sem padrão MVP (índices acumulados):%s\n", t.c_str()); } }
    return false;
  }
  ++g_cullEval;
  struct { float lo[3], hi[3]; } a;
  float m[4][4];
  if (!DrawClipBox(f, c, cull, m, a.lo, a.hi)) { ++g_cullNoData; return false; }
  int outside[6] = {};  // -x +x -y +y -z +z (clip D3D: -w<=x<=w, -w<=y<=w, 0<=z<=w)
  float sx0 = 1e30f, sx1 = -1e30f, sy0 = 1e30f, sy1 = -1e30f; bool allFront = true; float minW = 1e30f;
  for (int i = 0; i < 8; ++i) {
    float v[4] = {(i & 1) ? a.hi[0] : a.lo[0], (i & 2) ? a.hi[1] : a.lo[1], (i & 4) ? a.hi[2] : a.lo[2], 1.0f};
    float cl[4];
    for (int r = 0; r < 4; ++r) cl[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2] + m[r][3] * v[3];
    float w = cl[3];
    if (cl[0] < -w) ++outside[0]; if (cl[0] > w) ++outside[1];
    if (cl[1] < -w) ++outside[2]; if (cl[1] > w) ++outside[3];
    if (cl[2] < 0) ++outside[4]; if (cl[2] > w) ++outside[5];
    minW = std::min(minW, w);
    if (w <= 1e-6f) allFront = false;
    else { float x = cl[0] / w, y = cl[1] / w; sx0 = std::min(sx0, x); sx1 = std::max(sx1, x); sy0 = std::min(sy0, y); sy1 = std::max(sy1, y); }
  }
  for (int k = 0; k < 6; ++k) if (outside[k] == 8) return true;
  if (allFront) {
    float px = (sx1 - sx0) * 0.5f * float(g_config.renderWidth), py = (sy1 - sy0) * 0.5f * float(g_config.renderHeight);
    if (px < 2.0f && py < 2.0f) return true;
    // LOD por área (só com autorização do dono): NIER_CULL_AREA=<fração da tela>, ex. 0.01 = desenhos de cenário
    // cuja caixa projetada cobre menos de 1 % da tela não são desenhados. Padrão 0 = desligado.
    static float areaFrac = std::getenv("NIER_CULL_AREA") ? float(std::atof(std::getenv("NIER_CULL_AREA"))) : 0.0f;
    if (areaFrac > 0 && px * py < areaFrac * float(g_config.renderWidth) * float(g_config.renderHeight)) return true;
    // C1-H9 histograma: índices do cenário por distância (w de recorte do canto mais próximo da caixa)
    static const float edges[] = {5, 10, 20, 40, 80, 160, 320};
    int bucket = 0; while (bucket < 7 && minW >= edges[bucket]) ++bucket;
    g_lodHist[bucket] += c.indexCount;
    // LOD por distância (autorizado pelo dono: "efeitos podem reduzir se jogável"): cenário cuja parte mais próxima
    // está além de NIER_LOD_DIST não é desenhado. Só cenário (classe cor, não UP), nunca o que cruza o plano da câmera.
    static float lodDist = std::getenv("NIER_LOD_DIST") ? float(std::atof(std::getenv("NIER_LOD_DIST"))) : 0.0f;
    float dist = g_abMode == 8 ? (lodDist > 0 ? lodDist : 60.0f) : lodDist;
    if (dist > 0 && minW > dist) { g_lodCulledIdx += c.indexCount; return true; }
  }
  return false;
}
// Descarte de desenho com osso (skinning na GPU) fora da tela. O vértice deformado é Σ w_b M_b p com Σ w_b = 1
// e p na caixa da malha em repouso: fica no fecho das caixas M_b(caixa) dos ossos usados. Se os 8 cantos de todas essas
// caixas, levados ao recorte pelas linhas do VS (opos = VC[k]·pos), ficam fora do mesmo plano (lados, perto), o
// desenho não aparece. Linhas do recorte lidas do VS (pares de componentes do dot mantêm a ordem verdadeira do VC).
int g_drawTargetW = 640, g_drawTargetH = 360;  // alvo do desenho atual
struct SkinClip { bool ok = false; int row[4] = {-1, -1, -1, -1}; };
SkinClip ParseSkinClip(const std::string& src) {
  SkinClip sc;
  static const std::regex re(R"(vec4 va = r\[\d+\]\.\w{4};\n\s*vec4 vb = VC\[(\d+)\]\.(\w{4});\n\s*vec4 vr = vec4\(dot\(va, vb\)\);\n\s*opos\.([xyzw]) = vr\.)");
  int n = 0;
  for (auto it = std::sregex_iterator(src.begin(), src.end(), re); it != std::sregex_iterator(); ++it) {
    const std::string sw = (*it)[2].str();
    if (sw.find('x') == std::string::npos || sw.find('y') == std::string::npos || sw.find('z') == std::string::npos || sw.find('w') == std::string::npos) return sc;
    const int r = int(std::string("xyzw").find((*it)[3].str()[0]));
    if (sc.row[r] >= 0) return sc;
    sc.row[r] = std::stoi((*it)[1].str()); ++n;
  }
  sc.ok = n == 4;
  return sc;
}
uint64_t g_skinCulled = 0, g_skinCullEval = 0;
float g_skinPx = 0; int g_skinPosInput = -1;  // pixels do alvo por unidade da malha em repouso (0 = desconhecido), do desenho atual
bool SkinOffscreen(const Frame& f, const Cmd& c, const Program& p, const uint8_t* state) {
  g_skinPx = 0; g_skinPosInput = -1;
  static const bool off = std::getenv("NIER_NO_SKIN_CULL") != nullptr;
  static const bool dbg = std::getenv("NIER_SKIN_CULL_DEBUG") != nullptr;
  static uint64_t why[6] = {}; static uint64_t calls = 0;
  if (dbg && ++calls % 2000 == 0) std::fprintf(stderr, "[nier-osso-corte] recusas: vtf %llu padrão %llu entradas %llu ossos %llu caixa/paleta %llu\n", (unsigned long long)why[0], (unsigned long long)why[1], (unsigned long long)why[2], (unsigned long long)why[3], (unsigned long long)why[4]);
  if (off || CpuSkin() || !c.vs) return false;
  if (p.vtf.size() != 1) { ++why[0]; return false; }
  static std::unordered_map<uint64_t, SkinClip> clips;
  auto ci = clips.find(c.vs->key);
  if (ci == clips.end()) ci = clips.emplace(c.vs->key, ParseSkinClip(c.vs->source)).first;
  const SkinClip& sc = ci->second;
  if (!sc.ok) { ++why[1]; return false; }
  int idxIn = -1, wIn = -1; std::vector<int> posIn;
  if (!SkinInputs(c, idxIn, wIn, &posIn, nullptr, true) || posIn.size() != 1 || !c.vertexData[idxIn] || !c.vertexData[posIn[0]]) { ++why[2]; return false; }
  ++g_skinCullEval;
  if (std::getenv("NIER_SKIN_CULL_DEBUG") && g_skinCullEval % 500 == 0) std::fprintf(stderr, "[nier-osso-corte] %llu avaliados, %llu fora da tela\n", (unsigned long long)g_skinCullEval, (unsigned long long)g_skinCulled);
  // ossos usados (cache por serial do atributo de índices)
  int lo = 1 << 30, hi = -1;
  const auto& idata = c.vertexData[idxIn];
  auto& meta = BoneDataFor(idata);
  if (meta.rangeReady) { lo = meta.minimum; hi = meta.maximum; }
  else {
    static std::vector<float> tmp; tmp.resize(size_t(c.vertexCount) * 4);
    if (!ConvertInput(idata->input, idata->raw.data(), idata->endian, 0, c.vertexCount, tmp.data())) return false;
    for (float v : tmp) { int b = int(v); lo = std::min(lo, b); hi = std::max(hi, b); }
    meta.minimum = lo; meta.maximum = hi; meta.rangeReady = true;
  }
  if (hi < 0 || lo < 0 || hi - lo > 255) { ++why[3]; return false; }
  const auto& wdata = c.vertexData[wIn];
  if (!wdata) { ++why[3]; return false; }
  if (meta.weightSerial != wdata->serial) {
    static std::vector<float> ti, tw; ti.resize(size_t(c.vertexCount) * 4); tw.resize(size_t(c.vertexCount) * 4);
    std::vector<uint16_t> set;
    if (wdata && ConvertInput(idata->input, idata->raw.data(), idata->endian, 0, c.vertexCount, ti.data()) && ConvertInput(wdata->input, wdata->raw.data(), wdata->endian, 0, c.vertexCount, tw.data())) {
      std::vector<uint8_t> used(256, 0);
      for (size_t k = 0; k < ti.size(); ++k) if (tw[k] > 0.0f) { int b = int(ti[k]); if (b >= 0 && b < 256) used[b] = 1; }
      for (int b = 0; b < 256; ++b) if (used[b]) set.push_back(uint16_t(b));
    }
    meta.weighted = std::move(set);
    meta.weightSerial = wdata->serial;
  }
  if (meta.weighted.empty()) { ++why[3]; return false; }
  // caixa da malha em repouso
  const auto& pdata = c.vertexData[posIn[0]];
  const auto& a = BoundsFor(pdata);
  if (!a.valid || !std::isfinite(a.lo[0]+a.lo[1]+a.lo[2]+a.hi[0]+a.hi[1]+a.hi[2])) return false;
  // linhas do recorte
  float m[4][4];
  const size_t literals = c.vs->literals.size() / 4;
  for (int r = 0; r < 4; ++r) {
    const int k = sc.row[r];
    if (k < 0 || size_t(k) >= c.vs->constMap.size()) return false;
    const size_t reg = c.vs->constMap[k];
    if (reg >= 256 - literals) return false;
    for (int q = 0; q < 4; ++q) m[r][q] = BEF(Field(state, kVertexConstants + reg * 16 + 4 * q));
  }
  // paleta (float4 1D linear): linha c do osso b = texel 4b + c
  auto t = xenos::DecodeFetch(Field(state, kFetchConstants + 24 * p.vtf[0].slot));
  if (t.format != xenos::k32323232Float || t.height != 1 || t.tiled || uint32_t(4 * hi + 3) > t.width) { ++why[4]; return false; }
  const uint8_t* src = PaletteAt(c, t.base + uint32_t(4 * lo) * 16, uint32_t(4 * (hi - lo + 1)) * 16);
  if (!src) { ++why[4]; return false; }
  // margem de 2 % da caixa (pesos com soma ~1)
  float ext[3], lo3[3], hi3[3];
  for (int k = 0; k < 3; ++k) { ext[k] = (a.hi[k] - a.lo[k]) * 0.02f + 1e-3f; lo3[k] = a.lo[k] - ext[k]; hi3[k] = a.hi[k] + ext[k]; }
  int outside[5] = {};  // -x +x -y +y perto
  int total = 0;
  float scaleMax = 0, scaleMin = 1e30f;
  float sx0 = 1e30f, sx1 = -1e30f, sy0 = 1e30f, sy1 = -1e30f; bool allFront = true; float minW = 1e30f;
  for (int b : meta.weighted) {
    if (b < lo || b > hi) continue;
    float bm[3][4];
    for (int r = 0; r < 3; ++r) for (int q = 0; q < 4; ++q) { uint8_t e[4]; std::memcpy(e, src + (size_t(4 * (b - lo) + r) * 4 + q) * 4, 4); xenos::Swap(e, 4, t.endian); std::memcpy(&bm[r][q], e, 4); }
    { float n = 0; for (int r = 0; r < 3; ++r) for (int q = 0; q < 3; ++q) n = std::max(n, std::fabs(bm[r][q])); scaleMax = std::max(scaleMax, n); scaleMin = std::min(scaleMin, n); }
    for (int i = 0; i < 8; ++i) {
      const float v[3] = {(i & 1) ? hi3[0] : lo3[0], (i & 2) ? hi3[1] : lo3[1], (i & 4) ? hi3[2] : lo3[2]};
      float w4[4];
      for (int r = 0; r < 3; ++r) w4[r] = bm[r][0] * v[0] + bm[r][1] * v[1] + bm[r][2] * v[2] + bm[r][3];
      w4[3] = 1.0f;
      float cl[4];
      for (int r = 0; r < 4; ++r) cl[r] = m[r][0] * w4[0] + m[r][1] * w4[1] + m[r][2] * w4[2] + m[r][3] * w4[3];
      if (!std::isfinite(cl[0] + cl[1] + cl[2] + cl[3])) return false;
      const float w = cl[3]; minW = std::min(minW, w);
      if (w <= 1e-6f) allFront = false; else { sx0 = std::min(sx0, cl[0] / w); sx1 = std::max(sx1, cl[0] / w); sy0 = std::min(sy0, cl[1] / w); sy1 = std::max(sy1, cl[1] / w); }
      outside[0] += cl[0] < -w; outside[1] += cl[0] > w; outside[2] += cl[1] < -w; outside[3] += cl[1] > w; outside[4] += cl[2] < 0;
      ++total;
    }
  }
  if (dbg && (calls % 997) == 0) std::fprintf(stderr, "[nier-osso-corte] escala %.3g..%.3g idx %u ossos %d-%d cantos %d fora %d %d %d %d %d | m0 %.3g %.3g %.3g %.3g | caixa %.3g..%.3g\n", scaleMin, scaleMax, c.indexCount, lo, hi, total, outside[0], outside[1], outside[2], outside[3], outside[4], m[0][0], m[0][1], m[0][2], m[0][3], a.lo[0], a.hi[0]);
  static std::map<uint64_t, std::pair<uint64_t, uint64_t>> perPs;  // ps -> (avaliados, cortados)
  auto& pp = perPs[c.ps ? c.ps->key : 0]; ++pp.first;
  if (dbg && g_skinCullEval % 3000 == 0) { std::string t; char b[64]; for (auto& [k, v] : perPs) { std::snprintf(b, sizeof b, " %08llX:%llu/%llu", (unsigned long long)(k >> 32), (unsigned long long)v.second, (unsigned long long)v.first); t += b; } std::fprintf(stderr, "[nier-osso-corte] por PS cortados/avaliados:%s\n", t.c_str()); }
  for (int k = 0; k < 5; ++k) if (outside[k] == total) { ++g_skinCulled; ++pp.second; return true; }
  // ossos com escala zero (partes do modelo escondidas pelo jogo): tudo cai num ponto, nenhum pixel
  if (allFront && total && (sx1 - sx0) * 0.5f * float(g_config.renderWidth) < 0.5f && (sy1 - sy0) * 0.5f * float(g_config.renderHeight) < 0.5f) { ++g_skinCulled; ++pp.second; return true; }
  if (allFront && total && minW > 1e-3f) {
    float n = 0;  // maior linha da matriz dos ossos (escala) x projeção, no ponto mais próximo
    for (int r = 0; r < 2; ++r) n = std::max(n, std::sqrt(m[r][0] * m[r][0] + m[r][1] * m[r][1] + m[r][2] * m[r][2]) * 0.5f * float(r ? g_drawTargetH : g_drawTargetW));
    g_skinPx = n * scaleMax / minW; g_skinPosInput = posIn[0];
  }
  return false;
}
struct Redirect { uint64_t key = 0; int w = 0, h = 0; bool passStart = false; bool skip = false; float scale = 1.0f; };
std::vector<Redirect> g_redirects;
uint32_t g_bloomSkips = 0;
// C1-J1 agrupamentos por malha estática (GP da Utgard sombreia a FAIXA de vértices de cada chamada): a malha do
// cenário vira grupos de até kClusterVerts vértices contíguos num VBO reordenado (duplicatas na borda), cada um com
// caixa; por quadro só os grupos dentro do frustum (e da distância NIER_LOD_DIST, se ligada) são desenhados, os
// consecutivos numa chamada só. Sem perda visual. NIER_NO_CLUSTER=1 desliga; padrão na Mali e NIER_MALI_LIKE.
// LOD por grupo (29/11): a vila manda ~450 mil vértices para 230 mil pixels. Cada grupo ganha versões simplificadas
// (meshoptimizer, bordas do grupo travadas = sem fresta; UV, cor e normal entram no erro) e o desenho usa a menor
// cujo erro projetado fica abaixo de NIER_LOD_PX pixels do alvo (0 desliga). Montagem em thread de fundo.
constexpr int kLods = 4;  // 0 = malha original
struct ClusterMesh {
  bool ok = false;
  std::vector<GLuint> vbo; std::vector<buffers::Layout> layout;
  GLuint ibo = 0;
  struct Cl { uint32_t first[kLods], count[kLods]; float error[kLods]; float lo[3], hi[3]; uint32_t verts; float magnitude = 1; };
  std::vector<Cl> cl;
  std::vector<std::weak_ptr<const buffers::Payload>> refs;
  std::shared_ptr<struct ClusterJob> job;
  uint64_t used = 0; uint32_t frames = 0; bool asked = false;
};
struct ClusterJob {
  std::vector<buffers::Ref> inputs; buffers::Ref indices;
  uint32_t vertexCount = 0, indexCount = 0; int posInput = 0; GLenum mode = 0; bool opaque = false;
  std::vector<std::vector<uint8_t>> vbo; std::vector<uint16_t> idx; std::vector<ClusterMesh::Cl> cl;
  std::vector<uint32_t> order;  // vértice original de cada posição do VBO reordenado
  bool ok = false; std::atomic<bool> done{false};
};
std::mutex g_clusterMx; std::condition_variable g_clusterCv; std::deque<std::function<void()>> g_clusterQueue;
uint64_t g_clIdxIn = 0, g_clIdxOut = 0;
std::unordered_map<uint64_t, ClusterMesh> g_clusters;
uint64_t g_clVertsIn = 0, g_clVertsDrawn = 0, g_clDraws = 0, g_clCalls = 0;
float LodPixels() { static const float v = std::getenv("NIER_LOD_PX") ? float(std::atof(std::getenv("NIER_LOD_PX"))) : 0.0f; return v; }
bool MvpRows(const Cmd& c, const CullInfo& cull, const uint8_t* state, float m[4][4]) {
  size_t literals = c.vs->literals.size() / 4;
  for (int r = 0; r < 4; ++r) {
    int k = cull.row[r];
    if (k < 0 || size_t(k) >= c.vs->constMap.size()) return false;
    size_t reg = c.vs->constMap[k];
    if (reg >= 256 - literals) return false;
    for (int cc = 0; cc < 4; ++cc) m[r][cc] = BEF(Field(state, kVertexConstants + reg * 16 + 4 * cc));
  }
  return true;
}
bool ClusterOn() {
  static int on = -1;
  if (on < 0) on = std::getenv("NIER_NO_CLUSTER") ? 0 : (g_mali || std::getenv("NIER_MALI_LIKE") || std::getenv("NIER_CLUSTER")) ? 1 : 0;
  return on == 1;
}
// Solda sem perda: vértices iguais byte a byte em todos os atributos viram um só (o exportador do jogo duplica:
// personagens têm 57.731 vértices e 21.623 únicos). Reescreve só os índices.
size_t WeldExact(std::vector<uint32_t>& list, const std::vector<buffers::Ref>& inputs, uint32_t vertexCount) {
  std::vector<int32_t> canon(vertexCount, -1);
  std::unordered_multimap<uint64_t, uint32_t> seen;
  seen.reserve(vertexCount);
  size_t unique = 0;
  for (uint32_t& v : list) {
    if (canon[v] < 0) {
      uint64_t h = 1469598103934665603ull;
      for (const auto& d : inputs) { const size_t e = d->layout.bytes; const uint8_t* q = d->bytes.data() + size_t(v) * e; for (size_t k = 0; k < e; k += 4) { uint32_t w; std::memcpy(&w, q + k, 4); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; } }
      auto [a, b] = seen.equal_range(h);
      for (; a != b && canon[v] < 0; ++a) {
        bool same = true;
        for (const auto& d : inputs) { const size_t e = d->layout.bytes; if (std::memcmp(d->bytes.data() + size_t(v) * e, d->bytes.data() + size_t(a->second) * e, e)) { same = false; break; } }
        if (same) canon[v] = int32_t(a->second);
      }
      if (canon[v] < 0) { canon[v] = int32_t(v); seen.emplace(h, v); ++unique; }
    }
    v = uint32_t(canon[v]);
  }
  return unique;
}
// Resultado das simplificações guardado por CONTEÚDO (índices, vértices e parâmetros), na memória e em disco: a malha
// que sai da tela e volta, ou a partida seguinte, não refaz o meshopt (na vila a thread de fundo gastava 7 % de um
// núcleo e o nível reduzido demorava a aparecer no giro). NIER_LOD_CACHE=0 desliga, NIER_LOD_CACHE_VERIFY=1 refaz e
// compara; arquivo em NIER_LOD_CACHE_FILE ou ao lado do cache de pipelines. Só a thread de fundo usa.
struct LodCache {
  static constexpr uint32_t kMagic = 0x3144434C, kVersion = 2, kMax = 24u << 20;
  std::unordered_map<uint64_t, std::vector<uint8_t>> map;
  std::string path; FILE* out = nullptr; size_t total = 0; uint64_t hits = 0, misses = 0; bool verify = false;
  static bool On() { static const bool v = !std::getenv("NIER_LOD_CACHE") || std::atoi(std::getenv("NIER_LOD_CACHE")) != 0; return v; }
  static LodCache& Get() { static LodCache* c = new LodCache; return *c; }
  static uint64_t Mix(uint64_t h, const void* p, size_t n) {
    const uint8_t* q = static_cast<const uint8_t*>(p);
    for (; n >= 8; n -= 8, q += 8) { uint64_t w; std::memcpy(&w, q, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; }
    uint64_t w = n; std::memcpy(reinterpret_cast<uint8_t*>(&w), q, n ? n : 0);
    h = (h ^ w ^ (uint64_t(n) << 56)) * 0x9E3779B97F4A7C15ull; return h ^ (h >> 32);
  }
  static uint64_t MixInput(uint64_t h, const buffers::Ref& d) {
    // O descritor entra na chave: os mesmos bytes com outro formato, sinal ou expoente viram outros números no simplify.
    const VertexInput& in = d->input;
    const uint64_t m[6] = {d->layout.bytes, d->bytes.size(), d->raw.size(), uint64_t(d->endian) << 32 | d->count,
                           uint64_t(in.format) << 32 | uint64_t(in.isSigned) << 1 | uint64_t(in.isInteger),
                           uint64_t(uint32_t(in.expAdjust)) << 32 ^ uint64_t(in.offset) << 16 ^ in.stride};
    h = Mix(h, m, sizeof m); h = Mix(h, d->bytes.data(), d->bytes.size()); return Mix(h, d->raw.data(), d->raw.size());
  }
  LodCache() {
    verify = std::getenv("NIER_LOD_CACHE_VERIFY") != nullptr;
    if (const char* f = std::getenv("NIER_LOD_CACHE_FILE")) path = f;
    else if (const char* f = std::getenv("NXGL_PIPELINE_CACHE")) { path = f; const size_t cut = path.rfind('/'); path = (cut == std::string::npos ? std::string() : path.substr(0, cut + 1)) + "lods.bin"; }
    if (path.empty()) return;
    long good = 0; bool header = false;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
      uint32_t h[2];
      if (std::fread(h, 4, 2, f) == 2 && h[0] == kMagic && h[1] == kVersion) {
        header = true; good = 8;
        struct { uint64_t key, sum; uint32_t size, pad; } r;
        while (std::fread(&r, sizeof r, 1, f) == 1 && r.size <= kMax && total + r.size <= kMax) {
          std::vector<uint8_t> v(r.size);
          if (std::fread(v.data(), 1, r.size, f) != r.size || Mix(r.key, v.data(), v.size()) != r.sum) break;
          total += r.size; good += long(sizeof r + r.size); map.emplace(r.key, std::move(v));
        }
      }
      std::fclose(f);
    }
    out = std::fopen(path.c_str(), header ? "r+b" : "w+b");
    if (!out) return;
    if (header) { if (ftruncate(fileno(out), good)) {} std::fseek(out, good, SEEK_SET); }
    else { const uint32_t h[2] = {kMagic, kVersion}; std::fwrite(h, 4, 2, out); }
  }
  const std::vector<uint8_t>* Find(uint64_t k) { auto it = map.find(k); if (it == map.end()) { ++misses; return nullptr; } ++hits; return &it->second; }
  void Store(uint64_t k, std::vector<uint8_t> v) {
    if (total + v.size() > kMax || map.count(k)) return;
    if (out) { struct { uint64_t key, sum; uint32_t size, pad; } r{k, Mix(k, v.data(), v.size()), uint32_t(v.size()), 0}; std::fwrite(&r, sizeof r, 1, out); std::fwrite(v.data(), 1, v.size(), out); std::fflush(out); }
    total += v.size(); map.emplace(k, std::move(v));
  }
};
struct LodPack {  // serialização dos resultados
  std::vector<uint8_t> b; const uint8_t* q = nullptr; const uint8_t* end = nullptr; bool bad = false;
  template <class T> void Put(const T& v) { const size_t n = b.size(); b.resize(n + sizeof v); std::memcpy(&b[n], &v, sizeof v); }
  template <class T> void PutV(const std::vector<T>& v) { Put(uint32_t(v.size())); const size_t n = b.size(); b.resize(n + v.size() * sizeof(T)); if (!v.empty()) std::memcpy(&b[n], v.data(), v.size() * sizeof(T)); }
  template <class T> void Take(T& v) { if (size_t(end - q) < sizeof v) { bad = true; return; } std::memcpy(&v, q, sizeof v); q += sizeof v; }
  template <class T> void TakeV(std::vector<T>& v) { uint32_t n = 0; Take(n); if (bad || size_t(end - q) / sizeof(T) < n) { bad = true; return; } v.resize(n); if (n) std::memcpy(v.data(), q, n * sizeof(T)); q += n * sizeof(T); }
};
bool InputsComplete(const std::vector<buffers::Ref>& inputs, uint32_t n) {
  for (const auto& d : inputs) if (!d || d->layout.bytes % 4 || d->bytes.size() < size_t(n) * d->layout.bytes) return false;
  return true;
}
bool FillClusterVbo(ClusterJob& j) {
  for (const auto& d : j.inputs) {
    const size_t e = d->layout.bytes;
    if (d->bytes.size() < size_t(j.vertexCount) * e) return false;
    std::vector<uint8_t> tmp(j.order.size() * e);
    for (size_t k = 0; k < j.order.size(); ++k) std::memcpy(&tmp[k * e], &d->bytes[size_t(j.order[k]) * e], e);
    j.vbo.push_back(std::move(tmp));
  }
  return true;
}
bool BuildCluster(ClusterJob& j) {
  static const uint32_t kClusterVerts = std::getenv("NIER_CLUSTER_VERTS") ? uint32_t(std::atoi(std::getenv("NIER_CLUSTER_VERTS"))) : 384;
  const auto& idxBytes = j.indices->bytes;
  if (idxBytes.size() < size_t(j.indexCount) * 2) return false;
  const uint16_t* src = reinterpret_cast<const uint16_t*>(idxBytes.data());
  std::vector<uint32_t> list;  // tira (com emendas degeneradas) -> lista, sentido alternado
  if (j.mode == GL_TRIANGLE_STRIP) {
    list.reserve(size_t(j.indexCount) * 3);
    for (uint32_t k = 2; k < j.indexCount; ++k) {
      uint32_t a = src[k - 2], b = src[k - 1], d = src[k];
      if (a == b || b == d || a == d) continue;
      if (k & 1) { list.push_back(b); list.push_back(a); list.push_back(d); } else { list.push_back(a); list.push_back(b); list.push_back(d); }
    }
  } else list.assign(src, src + j.indexCount);
  if (list.empty() || list.size() % 3) return false;
  for (uint32_t v : list) if (v >= j.vertexCount) return false;
  if (!InputsComplete(j.inputs, j.vertexCount)) return false;
  WeldExact(list, j.inputs, j.vertexCount);
  auto toFloats = [&](const buffers::Ref& d, std::vector<float>& out) {
    out.resize(size_t(j.vertexCount) * 4);
    return d && d->count >= j.vertexCount && ConvertInput(d->input, d->raw.data(), d->endian, 0, j.vertexCount, out.data());
  };
  std::vector<float> pos;
  if (!toFloats(j.inputs[size_t(j.posInput)], pos)) return false;
  for (float f : pos) if (!std::isfinite(f)) return false;
  // Ordem espacial só em desenho opaco: com mistura a ordem dos triângulos muda a imagem.
  if (j.opaque) { std::vector<uint32_t> sorted(list.size()); meshopt_spatialSortTriangles(sorted.data(), list.data(), list.size(), pos.data(), j.vertexCount, 16); list.swap(sorted); }
  std::vector<std::vector<float>> attrs;
  int scalars = 0;
  for (size_t i = 0; i < j.inputs.size(); ++i) {
    if (int(i) == j.posInput || scalars + 4 > 28) continue;
    std::vector<float> a;
    if (!toFloats(j.inputs[i], a)) return false;
    attrs.push_back(std::move(a)); scalars += 4;
  }
  std::vector<uint32_t> order; order.reserve(list.size());
  std::vector<int32_t> local(j.vertexCount, -1);
  std::vector<uint32_t> touched, tri;
  std::vector<uint16_t> lodIdx[kLods];
  auto close = [&] {
    if (tri.empty()) return true;
    ClusterMesh::Cl cur{}; const uint32_t base = uint32_t(order.size() - touched.size());
    for (int a = 0; a < 3; ++a) { cur.lo[a] = 1e30f; cur.hi[a] = -1e30f; }
    cur.verts = uint32_t(touched.size());
    const size_t nv = touched.size();
    std::vector<float> lp(nv * 3), la(nv * size_t(std::max(scalars, 1)));
    for (size_t k = 0; k < nv; ++k) {
      const float* q = &pos[size_t(touched[k]) * 4];
      for (int a = 0; a < 3; ++a) { lp[k * 3 + size_t(a)] = q[a]; cur.lo[a] = std::min(cur.lo[a], q[a]); cur.hi[a] = std::max(cur.hi[a], q[a]); }
      for (size_t s = 0; s < attrs.size(); ++s) for (int c = 0; c < 4; ++c) la[k * size_t(scalars) + s * 4 + size_t(c)] = attrs[s][size_t(touched[k]) * 4 + size_t(c)];
    }
    for (int a = 0; a < 3; ++a) cur.magnitude = std::max({cur.magnitude, std::fabs(cur.lo[a]), std::fabs(cur.hi[a])});
    std::vector<float> weights(size_t(std::max(scalars, 1)), 0.0f);
    for (int s = 0; s < scalars; ++s) {
      float lo = 1e30f, hi = -1e30f;
      for (size_t k = 0; k < nv; ++k) { float v = la[k * size_t(scalars) + size_t(s)]; if (!std::isfinite(v)) return false; lo = std::min(lo, v); hi = std::max(hi, v); }
      weights[size_t(s)] = hi - lo > 1e-6f ? 0.35f / std::max(hi - lo, 0.05f) : 0.0f;
    }
    const float scale = meshopt_simplifyScale(lp.data(), nv, 12);
    std::vector<uint32_t> prev = tri;
    cur.first[0] = uint32_t(lodIdx[0].size()); cur.count[0] = uint32_t(tri.size()); cur.error[0] = 0;
    for (uint32_t v : tri) lodIdx[0].push_back(uint16_t(base + v));
    for (int l = 1; l < kLods; ++l) {
      std::vector<uint32_t> out(tri.size()); float err = 0; size_t got = prev.size();
      if (LodPixels() > 0 && prev.size() >= 48) {
        const size_t target = std::max<size_t>(tri.size() >> l, 12) / 3 * 3;
        got = scalars ? meshopt_simplifyWithAttributes(out.data(), tri.data(), tri.size(), lp.data(), nv, 12, la.data(), size_t(scalars) * 4, weights.data(), size_t(scalars), nullptr, target, 0.3f, meshopt_SimplifyLockBorder | meshopt_SimplifyPermissive, &err)
                      : meshopt_simplify(out.data(), tri.data(), tri.size(), lp.data(), nv, 12, target, 0.3f, meshopt_SimplifyLockBorder, &err);
      }
      cur.first[l] = uint32_t(lodIdx[l].size());
      if (got && got * 10 < prev.size() * 9) {
        out.resize(got); meshopt_optimizeVertexCache(out.data(), out.data(), got, nv);
        cur.count[l] = uint32_t(got); cur.error[l] = std::max(err * scale, cur.error[l - 1]);
        for (uint32_t v : out) lodIdx[l].push_back(uint16_t(base + v));
        prev.swap(out);
      } else {  // sem ganho: este nível repete o anterior (mesmos índices, contíguos na faixa do nível)
        cur.count[l] = uint32_t(prev.size()); cur.error[l] = cur.error[l - 1];
        for (uint32_t v : prev) lodIdx[l].push_back(uint16_t(base + v));
      }
    }
    j.cl.push_back(cur);
    for (uint32_t v : touched) local[v] = -1;
    touched.clear(); tri.clear();
    return true;
  };
  for (size_t t = 0; t < list.size(); t += 3) {
    uint32_t need = 0;
    for (int k = 0; k < 3; ++k) if (local[list[t + size_t(k)]] < 0) ++need;
    if (touched.size() + need > kClusterVerts && !close()) return false;
    for (int k = 0; k < 3; ++k) {
      uint32_t v = list[t + size_t(k)];
      if (local[v] < 0) { local[v] = int32_t(touched.size()); touched.push_back(v); order.push_back(v); if (order.size() > 65535) return false; }
      tri.push_back(uint32_t(local[v]));
    }
  }
  if (!close()) return false;
  bool gain = j.cl.size() >= 2;
  for (const auto& k : j.cl) gain |= k.count[kLods - 1] * 4 < k.count[0] * 3;
  if (!gain) return false;  // malha pequena: sem ganho
  uint32_t base[kLods];
  for (int l = 0; l < kLods; ++l) { base[l] = uint32_t(j.idx.size()); j.idx.insert(j.idx.end(), lodIdx[l].begin(), lodIdx[l].end()); }
  for (auto& k : j.cl) for (int l = 0; l < kLods; ++l) k.first[l] += base[l];
  j.order = std::move(order);
  return FillClusterVbo(j);
}
// Com o cache: na falta, monta e guarda; no acerto, só refaz os VBOs reordenados.
bool BuildClusterCached(ClusterJob& j) {
  if (!LodCache::On()) return BuildCluster(j);
  auto& cache = LodCache::Get();
  static const uint32_t verts = std::getenv("NIER_CLUSTER_VERTS") ? uint32_t(std::atoi(std::getenv("NIER_CLUSTER_VERTS"))) : 384;
  const uint64_t head[] = {1, verts, uint64_t(LodPixels() > 0), j.vertexCount, j.indexCount, uint64_t(j.posInput), j.mode, j.opaque, uint64_t(kLods), j.inputs.size()};
  uint64_t key = LodCache::Mix(0xCBF29CE484222325ull, head, sizeof head);
  for (const auto& d : j.inputs) { if (!d) return BuildCluster(j); key = LodCache::MixInput(key, d); }
  key = LodCache::Mix(key, j.indices->bytes.data(), j.indices->bytes.size());
  auto pack = [](const ClusterJob& r, bool ok) { LodPack p; p.Put(uint8_t(ok)); if (ok) { p.PutV(r.idx); p.PutV(r.order); p.PutV(r.cl); } return std::move(p.b); };
  if (const auto* v = cache.Find(key)) {
    LodPack p; p.q = v->data(); p.end = p.q + v->size();
    uint8_t ok = 0; p.Take(ok);
    if (ok) { p.TakeV(j.idx); p.TakeV(j.order); p.TakeV(j.cl); }
    if (!p.bad) {
      for (uint32_t o : j.order) if (o >= j.vertexCount) p.bad = true;
      for (uint16_t i : j.idx) if (i >= j.order.size()) p.bad = true;
      for (const auto& k : j.cl) for (int l = 0; l < kLods; ++l) if (size_t(k.first[l]) + k.count[l] > j.idx.size()) p.bad = true;
    }
    if (!p.bad) {
      if (cache.verify) {
        ClusterJob r; r.inputs = j.inputs; r.indices = j.indices; r.vertexCount = j.vertexCount; r.indexCount = j.indexCount; r.posInput = j.posInput; r.mode = j.mode; r.opaque = j.opaque;
        const bool rok = BuildCluster(r); static uint64_t same = 0, diff = 0;
        (pack(r, rok) == *v ? same : diff)++; std::fprintf(stderr, "[nier-lod-cache] malha: %llu iguais, %llu diferentes\n", (unsigned long long)same, (unsigned long long)diff);
      }
      return ok && FillClusterVbo(j);
    }
    j.idx.clear(); j.order.clear(); j.cl.clear(); j.vbo.clear();
    cache.map.erase(key);
  }
  const bool ok = BuildCluster(j);
  cache.Store(key, pack(j, ok));
  return ok;
}
void ClusterWorker() {
  setpriority(PRIO_PROCESS, pid_t(syscall(SYS_gettid)), 10);
  for (;;) {
    std::function<void()> j;
    { std::unique_lock lock(g_clusterMx); g_clusterCv.wait(lock, [] { return !g_clusterQueue.empty(); }); j = std::move(g_clusterQueue.front()); g_clusterQueue.pop_front(); }
    j();
  }
}
void ClusterPost(std::function<void()> work) {
  static const bool sync = std::getenv("NIER_CLUSTER_SYNC") != nullptr;  // banco: resultado determinístico
  if (sync) { work(); return; }
  static std::once_flag once;
  std::call_once(once, [] { std::thread(ClusterWorker).detach(); });
  { std::lock_guard lock(g_clusterMx); g_clusterQueue.push_back(std::move(work)); }
  g_clusterCv.notify_one();
}
// LOD só de índices (mesmos vértices) para malha inteira: personagens com osso. Escolhido pelo erro projetado.
struct IndexLodJob {
  buffers::Ref indices, pos; std::vector<buffers::Ref> attrs, all; bool opaque = false;
  uint32_t vertexCount = 0, indexCount = 0; GLenum mode = 0;
  std::vector<uint16_t> idx; uint32_t first[kLods]{}, count[kLods]{}; float error[kLods]{};
  bool ok = false; std::atomic<bool> done{false};
};
struct IndexLod { uint32_t frames = 0; std::shared_ptr<IndexLodJob> job; GLuint ibo = 0; bool ok = false; uint64_t used = 0; std::vector<std::weak_ptr<const buffers::Payload>> refs; };
std::unordered_map<uint64_t, IndexLod> g_indexLods;
bool BuildIndexLod(IndexLodJob& j) {
  if (j.indices->bytes.size() < size_t(j.indexCount) * 2) return false;
  const uint16_t* src = reinterpret_cast<const uint16_t*>(j.indices->bytes.data());
  std::vector<uint32_t> list;
  if (j.mode == GL_TRIANGLE_STRIP) {
    for (uint32_t k = 2; k < j.indexCount; ++k) {
      uint32_t a = src[k - 2], b = src[k - 1], d = src[k];
      if (a == b || b == d || a == d) continue;
      if (k & 1) { list.push_back(b); list.push_back(a); list.push_back(d); } else { list.push_back(a); list.push_back(b); list.push_back(d); }
    }
  } else list.assign(src, src + j.indexCount);
  if (list.empty() || list.size() % 3) return false;
  for (uint32_t v : list) if (v >= j.vertexCount) return false;
  if (!InputsComplete(j.all, j.vertexCount)) return false;
  size_t used = 0; { std::vector<char> seen(j.vertexCount); for (uint32_t v : list) used += !std::exchange(seen[v], char(1)); }
  const size_t unique = WeldExact(list, j.all, j.vertexCount);
  if (unique * 20 < used * 19) {
    std::vector<uint32_t> o = list;
    if (j.opaque) meshopt_optimizeVertexCache(o.data(), o.data(), o.size(), j.vertexCount);
    j.first[0] = 0; j.count[0] = uint32_t(o.size());
    for (uint32_t v : o) j.idx.push_back(uint16_t(v));
  }
  if (!j.pos || list.size() < 600) return !j.idx.empty();
  std::vector<float> pos(size_t(j.vertexCount) * 4), a(size_t(j.vertexCount) * 4);
  if (!ConvertInput(j.pos->input, j.pos->raw.data(), j.pos->endian, 0, j.vertexCount, pos.data())) return !j.idx.empty();
  for (float f : pos) if (!std::isfinite(f)) return !j.idx.empty();
  int scalars = int(j.attrs.size()) * 4;
  std::vector<float> la(size_t(j.vertexCount) * size_t(std::max(scalars, 1))), weights(size_t(std::max(scalars, 1)));
  for (size_t s = 0; s < j.attrs.size(); ++s) {
    if (!ConvertInput(j.attrs[s]->input, j.attrs[s]->raw.data(), j.attrs[s]->endian, 0, j.vertexCount, a.data())) return false;
    for (size_t c = 0; c < 4; ++c) {
      float lo = 1e30f, hi = -1e30f;
      for (size_t v = 0; v < j.vertexCount; ++v) { float f = a[v * 4 + c]; if (!std::isfinite(f)) return !j.idx.empty(); la[v * size_t(scalars) + s * 4 + c] = f; lo = std::min(lo, f); hi = std::max(hi, f); }
      weights[s * 4 + c] = hi - lo > 1e-6f ? 0.04f / std::max(hi - lo, 0.05f) : 0.0f;
    }
  }
  const float scale = meshopt_simplifyScale(pos.data(), j.vertexCount, 16);
  size_t last = list.size();
  j.first[1] = j.first[0];
  for (int l = 1; l < kLods; ++l) {
    std::vector<uint32_t> out(list.size()); float err = 0;
    const size_t target = std::max<size_t>(list.size() >> l, 36) / 3 * 3;
    size_t got = scalars ? meshopt_simplifyWithAttributes(out.data(), list.data(), list.size(), pos.data(), j.vertexCount, 16, la.data(), size_t(scalars) * 4, weights.data(), size_t(scalars), nullptr, target, 0.1f, meshopt_SimplifyPermissive, &err)
                         : meshopt_simplify(out.data(), list.data(), list.size(), pos.data(), j.vertexCount, 16, target, 0.1f, meshopt_SimplifyPermissive, &err);
    if (!got || got * 10 > last * 9) { j.first[l] = j.first[l - 1]; j.count[l] = j.count[l - 1]; j.error[l] = j.error[l - 1]; continue; }
    out.resize(got); last = got;
    meshopt_optimizeVertexCache(out.data(), out.data(), got, j.vertexCount);
    j.first[l] = uint32_t(j.idx.size()); j.count[l] = uint32_t(got); j.error[l] = std::max(err * scale, j.error[l - 1]);
    for (uint32_t v : out) j.idx.push_back(uint16_t(v));
  }
  return !j.idx.empty();
}
bool BuildIndexLodCached(IndexLodJob& j) {
  if (!LodCache::On()) return BuildIndexLod(j);
  auto& cache = LodCache::Get();
  const uint64_t head[] = {2, j.vertexCount, j.indexCount, j.mode, j.opaque, uint64_t(kLods), j.all.size(), j.attrs.size(), uint64_t(bool(j.pos))};
  uint64_t key = LodCache::Mix(0xCBF29CE484222325ull, head, sizeof head);
  for (const auto& d : j.all) { if (!d) return BuildIndexLod(j); const uint64_t role = (d == j.pos ? 1u : 0u) | (std::find(j.attrs.begin(), j.attrs.end(), d) != j.attrs.end() ? 2u : 0u); key = LodCache::Mix(key, &role, 8); key = LodCache::MixInput(key, d); }
  key = LodCache::Mix(key, j.indices->bytes.data(), j.indices->bytes.size());
  auto pack = [](const IndexLodJob& r, bool ok) { LodPack p; p.Put(uint8_t(ok)); if (ok) { p.PutV(r.idx); p.Put(r.first); p.Put(r.count); p.Put(r.error); } return std::move(p.b); };
  if (const auto* v = cache.Find(key)) {
    LodPack p; p.q = v->data(); p.end = p.q + v->size();
    uint8_t ok = 0; p.Take(ok);
    if (ok) { p.TakeV(j.idx); p.Take(j.first); p.Take(j.count); p.Take(j.error); }
    for (int l = 0; l < kLods; ++l) if (size_t(j.first[l]) + j.count[l] > j.idx.size()) p.bad = true;
    for (uint16_t i : j.idx) if (i >= j.vertexCount) p.bad = true;
    if (!p.bad) {
      if (cache.verify) {
        IndexLodJob r; r.indices = j.indices; r.pos = j.pos; r.attrs = j.attrs; r.all = j.all; r.opaque = j.opaque; r.vertexCount = j.vertexCount; r.indexCount = j.indexCount; r.mode = j.mode;
        const bool rok = BuildIndexLod(r); static uint64_t same = 0, diff = 0;
        (pack(r, rok) == *v ? same : diff)++; std::fprintf(stderr, "[nier-lod-cache] índices: %llu iguais, %llu diferentes\n", (unsigned long long)same, (unsigned long long)diff);
      }
      return ok;
    }
    j.idx.clear(); for (int l = 0; l < kLods; ++l) { j.first[l] = j.count[l] = 0; j.error[l] = 0; }
    cache.map.erase(key);
  }
  const bool ok = BuildIndexLod(j);
  cache.Store(key, pack(j, ok));
  return ok;
}
// Liga o índice reduzido e devolve a contagem (0 = usar o original).
uint32_t BindIndexLod(const Cmd& c, int posInput, float px, bool opaque, size_t& offset) {
  static const float limit = std::getenv("NIER_SKIN_LOD_PX") ? float(std::atof(std::getenv("NIER_SKIN_LOD_PX"))) : 0.7f;
  static const bool weld = !std::getenv("NIER_NO_WELD");
  static const bool dbg = std::getenv("NIER_SKIN_LOD_DEBUG") != nullptr;
  if (!weld || !c.residentIndices || !c.indexData || c.indexCount < 300 || c.vertexCount < 64) return 0;
  if (c.mode != GL_TRIANGLES && c.mode != GL_TRIANGLE_STRIP) return 0;
  for (uint32_t i = 0; i < c.inputCount; ++i) if (!c.vertexData[i] || g_transientUsed[i] || !(c.residentInputs & (1u << i))) return 0;  // g_drawRemap (ossos compactados) é função do valor original: a solda continua valendo
  if (limit <= 0 || px <= 0 || posInput < 0 || uint32_t(posInput) >= c.inputCount) { posInput = -1; px = 0; }
  uint64_t key = c.indexData->serial * 0x9E3779B97F4A7C15ull ^ (uint64_t(opaque) << 1 | uint64_t(posInput >= 0));
  for (uint32_t i = 0; i < c.inputCount; ++i) key = (key ^ c.vertexData[i]->serial) * 1099511628211ull;
  auto [it, inserted] = g_indexLods.try_emplace(key);
  IndexLod& m = it->second;
  if (inserted || m.used != g_frames.load()) ++m.frames;
  m.used = g_frames.load();
  // Malha dinâmica ganha serial novo a cada mudança: só vale montar o que está parado há 30 quadros (antes a thread de
  // fundo refazia tudo sem parar, 13 % de um núcleo).
  static const uint32_t settle = std::getenv("NIER_CLUSTER_SYNC") ? 1 : 30;
  if (m.frames == settle && !m.job) {
    auto j = std::make_shared<IndexLodJob>();
    j->indices = c.indexData; j->vertexCount = c.vertexCount; j->indexCount = c.indexCount; j->mode = c.mode; j->opaque = opaque;
    j->all.assign(c.vertexData, c.vertexData + c.inputCount);
    if (posInput >= 0 && opaque) {
      j->pos = c.vertexData[posInput];
      for (uint32_t i = 0; i < c.inputCount && j->attrs.size() < 5; ++i)  // normal/tangente/UV/cor; índices de osso (inteiros) ficam fora
        if (int(i) != posInput && !c.vertexData[i]->input.isInteger) j->attrs.push_back(c.vertexData[i]);
    }
    m.refs = {c.indexData};
    for (uint32_t i = 0; i < c.inputCount; ++i) m.refs.push_back(c.vertexData[i]);
    m.job = j;
    ClusterPost([j] { j->ok = BuildIndexLodCached(*j); j->done.store(true, std::memory_order_release); });
  }
  if (!m.job || !m.job->done.load(std::memory_order_acquire)) return 0;
  IndexLodJob& j = *m.job;
  if (!m.ok) {  // primeira vez pronto: envia e solta as referências fortes
    m.ok = true;
    if (j.ok && !j.idx.empty()) {
      glGenBuffers(1, &m.ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(j.idx.size() * 2), j.idx.data(), GL_STATIC_DRAW);
    }
    j.indices.reset(); j.pos.reset(); j.attrs.clear(); j.all.clear(); j.idx = {};
  }
  if (!m.ibo) return 0;
  int l = 0;
  while (px > 0 && l + 1 < kLods && j.count[l + 1] && j.error[l + 1] * px <= limit) ++l;
  if (dbg) std::fprintf(stderr, "[nier-lod-osso] idx %u vtx %u px/un %.2f erro %.4g %.4g %.4g -> %u %u %u %u nível %d\n", c.indexCount, c.vertexCount, px, j.error[1], j.error[2], j.error[3], j.count[0], j.count[1], j.count[2], j.count[3], l);
  if (!j.count[l]) return 0;
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
  offset = size_t(j.first[l]) * 2;
  return j.count[l];
}
const ClusterMesh* ClusterFor(const Cmd& c, const Program& p, bool opaque) {
  uint64_t key = c.indexData->serial * 0x9E3779B97F4A7C15ull ^ uint64_t(opaque);
  for (uint32_t i = 0; i < c.inputCount; ++i) key = (key ^ c.vertexData[i]->serial) * 1099511628211ull;
  auto [it, inserted] = g_clusters.try_emplace(key);
  ClusterMesh& m = it->second;
  if (inserted || m.used != g_frames.load()) ++m.frames;
  m.used = g_frames.load();
  static const uint32_t settle = std::getenv("NIER_CLUSTER_SYNC") ? 1 : 15;
  if (!m.asked && m.frames >= settle) {
    m.asked = true;
    auto j = std::make_shared<ClusterJob>();
    j->inputs.assign(c.vertexData, c.vertexData + c.inputCount); j->indices = c.indexData;
    j->vertexCount = c.vertexCount; j->indexCount = c.indexCount; j->posInput = p.cull.posInput; j->mode = c.mode; j->opaque = opaque;
    m.job = j;
    m.refs.push_back(c.indexData);
    for (uint32_t i = 0; i < c.inputCount; ++i) m.refs.push_back(c.vertexData[i]);
    ClusterPost([j] { j->ok = BuildClusterCached(*j); j->done.store(true, std::memory_order_release); });
  }
  if (m.job) {
    if (!m.job->done.load(std::memory_order_acquire)) return nullptr;
    auto j = std::move(m.job); m.job = nullptr;
    if (j->ok) {
      m.vbo.resize(j->vbo.size());
      for (size_t i = 0; i < j->vbo.size(); ++i) {
        glGenBuffers(1, &m.vbo[i]); glBindBuffer(GL_ARRAY_BUFFER, m.vbo[i]);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(j->vbo[i].size()), j->vbo[i].data(), GL_STATIC_DRAW);
        m.layout.push_back(j->inputs[i]->layout);
      }
      glGenBuffers(1, &m.ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(j->idx.size() * 2), j->idx.data(), GL_STATIC_DRAW);
      m.cl = std::move(j->cl);
      m.ok = true;
    }
  }
  return m.ok ? &m : nullptr;
}
void TrimClusters() {
  for (auto it = g_indexLods.begin(); it != g_indexLods.end();) {
    bool dead = g_frames.load() - it->second.used > (it->second.job ? 300u : 40u);
    for (auto& r : it->second.refs) if (r.expired()) dead = true;
    if (dead) { if (it->second.ibo) glDeleteBuffers(1, &it->second.ibo); it = g_indexLods.erase(it); } else ++it;
  }
  // entre quadros: malhas cujos dados saíram do cache ou sem uso há 120 quadros
  for (auto it = g_clusters.begin(); it != g_clusters.end();) {
    bool dead = g_frames.load() - it->second.used > 120;
    for (auto& r : it->second.refs) if (r.expired()) dead = true;
    if (dead) { for (GLuint b : it->second.vbo) glDeleteBuffers(1, &b); if (it->second.ibo) glDeleteBuffers(1, &it->second.ibo); it = g_clusters.erase(it); }
    else ++it;
  }
}
// Devolve true se desenhou (ou cortou tudo) pelos agrupamentos.
uint64_t g_clWhy[8] = {}; std::map<uint64_t, uint64_t> g_clNoMvp;  // recusas: 0 classe/up, 1 tira, 2 sem MVP, 3 pequeno, 4 IB não residente, 5 VB não residente, 6 sem malha
bool TryClusterDraw(const Cmd& c, const Program& p, const uint8_t* state) {
  if (!ClusterOn()) return false;
  static const uint32_t classes = std::getenv("NIER_CLUSTER_CLASSES") ? uint32_t(std::atoi(std::getenv("NIER_CLUSTER_CLASSES"))) : 1u;
  if (c.up || !(classes & (1u << g_drawClassCurrent))) { ++g_clWhy[0]; return false; }
  if (c.mode != GL_TRIANGLES && c.mode != GL_TRIANGLE_STRIP) { ++g_clWhy[1]; return false; }
  if (!p.cull.ok) { ++g_clWhy[2]; if (DiagOsso()) { g_clNoMvp[c.vs->key] += c.vertexCount; } return false; }
  static const uint32_t minIdx = std::getenv("NIER_CLUSTER_MIN") ? uint32_t(std::atoi(std::getenv("NIER_CLUSTER_MIN"))) : 3000;
  if (c.indexCount < minIdx) { ++g_clWhy[3]; return false; }
  if (!c.residentIndices || !c.indexData) { ++g_clWhy[4]; return false; }
  for (uint32_t i = 0; i < c.inputCount; ++i) if (!(c.residentInputs & (1u << i)) || !c.vertexData[i] || g_transientUsed[i] || g_drawRemap[i]) { ++g_clWhy[5]; return false; }
  if (p.cull.posInput < 0 || uint32_t(p.cull.posInput) >= c.inputCount) return false;
  float mvp[4][4];
  if (!MvpRows(c, p.cull, state, mvp)) return false;
  const ClusterMesh* m = ClusterFor(c, p, BE32(Field(state, kBlendControl)) == 0x00010001);
  if (!m) { ++g_clWhy[6]; return false; }
  static const char* requestedLod = std::getenv("NIER_LOD_DIST");
  static const float lodDistance = requestedLod ? float(std::atof(requestedLod)) : 80.f;
  const ClusterVisibility visibility(mvp);
  for (uint32_t i = 0; i < c.inputCount; ++i) {
    glBindBuffer(GL_ARRAY_BUFFER, m->vbo[i]);
    const auto& l = m->layout[i];
    glVertexAttribPointer(i, l.components, l.type, l.normalized ? GL_TRUE : GL_FALSE, l.bytes, nullptr);
  }
  SetAttribs(c.inputCount);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->ibo);
  g_clVertsIn += c.vertexCount; ++g_clDraws;
  uint32_t runFirst = 0, runCount = 0;
  auto flush = [&] {
    if (!runCount) return;
    if (!(g_abMode == 6)) glDrawElements(GL_TRIANGLES, GLsizei(runCount), GL_UNSIGNED_SHORT, reinterpret_cast<void*>(size_t(runFirst) * 2));
    ++g_clCalls; runCount = 0;
  };
  const float tw = float(g_drawTargetW), th = float(g_drawTargetH);
  const float px = std::max(std::sqrt(mvp[0][0] * mvp[0][0] + mvp[0][1] * mvp[0][1] + mvp[0][2] * mvp[0][2]) * tw,
                            std::sqrt(mvp[1][0] * mvp[1][0] + mvp[1][1] * mvp[1][1] + mvp[1][2] * mvp[1][2]) * th) * 0.5f;
  const float limit = LodPixels();
  for (const auto& k : m->cl) {
    if (!visibility.visible(k.lo, k.hi, k.magnitude, int(tw), int(th), lodDistance, requestedLod != nullptr)) {
      flush();
      continue;
    }
    const float nearW = visibility.nearest(k.lo, k.hi);
    int l = 0;
    if (limit > 0 && nearW > 0.05f) while (l + 1 < kLods && k.error[l + 1] * px <= limit * nearW) ++l;
    g_clIdxIn += k.count[0]; g_clIdxOut += k.count[l];
    if (runCount && runFirst + runCount != k.first[l]) flush();
    if (!runCount) runFirst = k.first[l];
    runCount += k.count[l]; g_clVertsDrawn += k.verts;
  }
  flush();
  return true;
}
uint64_t TargetKeyOf(const uint8_t* state);
// ---- Descarte por oclusão (29/11, Vulkan): na vila, 112 de 221 desenhos opacos não mostram pixel nenhum (atrás do
// morro e das muralhas), 39 % dos índices. No fim do passe da cena a caixa (com folga) de cada desenho é testada contra
// a profundidade; o resultado chega 2 quadros depois. Só some quem deu zero em dois testes seguidos; escondido é
// testado todo quadro e volta no primeiro teste com pixel. Desligado por padrão: na vila rende só ~0,4 ms. NIER_OCCLUSION=1 liga.
#ifdef NIER_RENDER_VULKAN
struct OccInstance { int id = 0; float at[3]{}; uint64_t seen = 0, tested = 0; int zeros = 0; bool hidden = false; };
struct OccMesh { std::vector<OccInstance> list; uint64_t used = 0; };
struct OccBox { int id; float m[4][4], lo[3], hi[3]; };
std::unordered_map<uint64_t, OccMesh> g_occMeshes;
std::vector<OccBox> g_occBoxes; uint64_t g_occTarget = 0;
std::unordered_map<int, std::pair<uint64_t, size_t>> g_occById;
int g_occNext = 0; uint64_t g_occSkipped = 0, g_occTests = 0, g_occEval = 0;
GLuint g_occProg = 0, g_occVbo = 0, g_occIbo = 0; GLint g_occM = -1, g_occLo = -1, g_occHi = -1;
bool OcclusionOn() { static const bool on = std::getenv("NIER_OCCLUSION") != nullptr; return on; }
void OcclusionBegin() {
  static std::vector<std::pair<int, bool>> results;
  nxgl::TakeOcclusion(results);
  for (auto [id, visible] : results) {
    auto it = g_occById.find(id); if (it == g_occById.end()) continue;
    auto mesh = g_occMeshes.find(it->second.first); if (mesh == g_occMeshes.end() || it->second.second >= mesh->second.list.size()) continue;
    OccInstance& o = mesh->second.list[it->second.second];
    if (visible) { o.zeros = 0; o.hidden = false; } else if (++o.zeros >= 2) o.hidden = true;
  }
  g_occBoxes.clear(); g_occTarget = 0;
  if (g_frames.load() % 64 == 0)  // malhas fora de uso
    for (auto it = g_occMeshes.begin(); it != g_occMeshes.end();) {
      if (g_frames.load() - it->second.used > 120) { for (auto& o : it->second.list) g_occById.erase(o.id); it = g_occMeshes.erase(it); } else ++it;
    }
}
// Devolve true se o desenho (opaco, com MVP reconhecido) estava escondido; agenda o teste da caixa.
bool Occluded(const Frame& f, const Cmd& c) {
  if (!OcclusionOn() || !c.vs || c.indexCount < 60) return false;
  const uint8_t* state = f.blob.data() + c.state;
  const uint32_t depth = BE32(Field(state, kDepthControl));
  if (BE32(Field(state, kBlendControl)) != 0x00010001 || (depth & 6) != 6 || ((depth >> 4) & 7) == 7) return false;
  const CullInfo& cull = CullInfoFor(*c.vs);
  if ((!cull.ok && !cull.ext) || !c.indexData) return false;
  const uint64_t target = TargetKeyOf(state);
  if (g_occTarget && g_occTarget != target) return false;
  OccBox b; struct { float lo[3], hi[3]; } box;
  if (!DrawClipBox(f, c, cull, b.m, box.lo, box.hi)) return false;
  for (int a = 0; a < 3; ++a) { const float e = (box.hi[a] - box.lo[a]) * 0.06f + 0.05f; b.lo[a] = box.lo[a] - e; b.hi[a] = box.hi[a] + e; }
  float nearW = 1e30f, center[4];
  for (int i = 0; i < 8; ++i) {
    const float v[3] = {(i & 1) ? b.hi[0] : b.lo[0], (i & 2) ? b.hi[1] : b.lo[1], (i & 4) ? b.hi[2] : b.lo[2]};
    const float w = b.m[3][0] * v[0] + b.m[3][1] * v[1] + b.m[3][2] * v[2] + b.m[3][3];
    const float z = b.m[2][0] * v[0] + b.m[2][1] * v[1] + b.m[2][2] * v[2] + b.m[2][3];
    nearW = std::min({nearW, w, z});
  }
  if (!(nearW > 0.01f)) return false;  // perto da câmera ou cruzando o plano próximo: sempre desenha
  for (int r = 0; r < 4; ++r) center[r] = b.m[r][0] * (box.lo[0] + box.hi[0]) * 0.5f + b.m[r][1] * (box.lo[1] + box.hi[1]) * 0.5f + b.m[r][2] * (box.lo[2] + box.hi[2]) * 0.5f + b.m[r][3];
  ++g_occEval;
  const uint64_t frame = g_frames.load();
  const uint64_t key = (c.indexData->serial * 0x9E3779B97F4A7C15ull ^ c.vertexData[cull.posInput]->serial) * 1099511628211ull ^ c.vs->key;
  OccMesh& mesh = g_occMeshes[key]; mesh.used = frame;
  // A mesma malha aparece em vários lugares: casa pela posição de recorte mais próxima da do quadro anterior.
  size_t best = mesh.list.size(); float bestD = 0.25f * center[3] + 1.0f;
  for (size_t k = 0; k < mesh.list.size(); ++k) {
    OccInstance& o = mesh.list[k];
    if (o.seen == frame) continue;
    const float d = std::fabs(o.at[0] - center[0]) + std::fabs(o.at[1] - center[1]) + std::fabs(o.at[2] - center[3]);
    if (d < bestD && frame - o.seen <= 2) { bestD = d; best = k; }
  }
  if (best == mesh.list.size()) {
    for (size_t k = 0; k < mesh.list.size(); ++k) if (frame - mesh.list[k].seen > 2) { best = k; break; }  // reaproveita vaga
    if (best == mesh.list.size()) {
      if (g_occNext >= 29000) return false;
      mesh.list.push_back({}); mesh.list.back().id = g_occNext++; g_occById[mesh.list.back().id] = {key, best};
    }
    OccInstance& n = mesh.list[best]; n.zeros = -2; n.hidden = false; n.tested = 0;  // novo: resultados atrasados da vaga antiga não contam
  }
  OccInstance& o = mesh.list[best];
  o.at[0] = center[0]; o.at[1] = center[1]; o.at[2] = center[3]; o.seen = frame;
  if (o.hidden || o.zeros != 0 || (frame + uint64_t(o.id)) % 6 == 0) {
    g_occTarget = target; b.id = o.id; g_occBoxes.push_back(b); o.tested = frame;
  }
  if (o.hidden) ++g_occSkipped;
  return o.hidden;
}
GLuint CompileShader(GLenum type, const char* src, const char* label);
void OcclusionFlush() {
  if (g_occBoxes.empty()) return;
  auto it = g_targets.find(g_occTarget);
  if (it == g_targets.end() || g_gl.fbo != it->second.fbo) { g_occBoxes.clear(); return; }  // o passe da cena já fechou: não abre outro
  if (!g_occProg) {
    const char* vs = "attribute vec4 a0;\nuniform vec4 M[4];\nuniform vec4 lo;\nuniform vec4 hi;\nvoid main(){\n  vec4 v = vec4(mix(lo.xyz, hi.xyz, a0.xyz), 1.0);\n"
                     "  vec4 opos = vec4(dot(M[0], v), dot(M[1], v), dot(M[2], v), dot(M[3], v));\n    gl_Position = vec4(opos.x, -opos.y, 2.0 * opos.z - opos.w, opos.w);\n}\n";
    const char* fs = "precision mediump float;\nvoid main(){ gl_FragColor = vec4(1.0); }\n";
    GLuint v = CompileShader(GL_VERTEX_SHADER, vs, "oclusao-v"), fr = CompileShader(GL_FRAGMENT_SHADER, fs, "oclusao-f");
    g_occProg = glCreateProgram(); glAttachShader(g_occProg, v); glAttachShader(g_occProg, fr);
    glBindAttribLocation(g_occProg, 0, "a0"); glLinkProgram(g_occProg); glDeleteShader(v); glDeleteShader(fr);  // LEVE_OK: uma vez
    g_occM = glGetUniformLocation(g_occProg, "M"); g_occLo = glGetUniformLocation(g_occProg, "lo"); g_occHi = glGetUniformLocation(g_occProg, "hi");
    float q[24]; for (int i = 0; i < 8; ++i) { q[i * 3] = float(i & 1); q[i * 3 + 1] = float((i >> 1) & 1); q[i * 3 + 2] = float((i >> 2) & 1); }
    static const uint16_t ix[36] = {0,1,2, 2,1,3, 4,6,5, 5,6,7, 0,4,1, 1,4,5, 2,3,6, 6,3,7, 0,2,4, 4,2,6, 1,5,3, 3,5,7};
    glGenBuffers(1, &g_occVbo); glBindBuffer(GL_ARRAY_BUFFER, g_occVbo); glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    glGenBuffers(1, &g_occIbo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_occIbo); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof ix, ix, GL_STATIC_DRAW);
  }
  UseProgram(g_occProg);
  glDisable(GL_BLEND); glDisable(GL_CULL_FACE); glEnable(GL_DEPTH_TEST); glDepthFunc(std::getenv("NIER_OCC_ALWAYS") ? GL_ALWAYS : GL_LEQUAL); glDepthMask(GL_FALSE); glColorMask(0, 0, 0, 0);
  glBindBuffer(GL_ARRAY_BUFFER, g_occVbo); SetAttribs(1); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_occIbo);
  static const bool dbgBox = std::getenv("NIER_OCC_DEBUG") != nullptr;
  if (dbgBox && g_frames.load() == 8) for (size_t k = 0; k < g_occBoxes.size() && k < 4; ++k) { const OccBox& b = g_occBoxes[k]; const float v[4] = {(b.lo[0] + b.hi[0]) / 2, (b.lo[1] + b.hi[1]) / 2, (b.lo[2] + b.hi[2]) / 2, 1}; float o[4]; for (int r = 0; r < 4; ++r) o[r] = b.m[r][0] * v[0] + b.m[r][1] * v[1] + b.m[r][2] * v[2] + b.m[r][3]; std::fprintf(stderr, "[nier-oclusao] id %d centro ndc %.3f %.3f %.5f w %.2f vp %d %d %d %d dr %.2f %.2f fbo %u prog %u\n", b.id, o[0] / o[3], o[1] / o[3], o[2] / o[3], o[3], g_gl.vp[0], g_gl.vp[1], g_gl.vp[2], g_gl.vp[3], g_gl.dr[0], g_gl.dr[1], g_gl.fbo, g_occProg); }
  for (const OccBox& b : g_occBoxes) {
    glUniform4fv(g_occM, 4, &b.m[0][0]);
    glUniform4f(g_occLo, b.lo[0], b.lo[1], b.lo[2], 0); glUniform4f(g_occHi, b.hi[0], b.hi[1], b.hi[2], 0);
    nxgl::SetOcclusionId(b.id);
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, nullptr);
    ++g_occTests;
  }
  nxgl::SetOcclusionId(-1);
  glColorMask(1, 1, 1, 1); g_gl.fixedValid = false; g_occBoxes.clear();
  static const bool dbg = std::getenv("NIER_OCC_DEBUG") != nullptr;
  if (dbg && g_frames.load() % 60 == 0) { std::fprintf(stderr, "[nier-oclusao] por quadro: avaliados %.0f escondidos %.0f caixas %.0f\n", g_occEval / 60.0, g_occSkipped / 60.0, g_occTests / 60.0); g_occEval = g_occSkipped = g_occTests = 0; }
}
#else
void OcclusionBegin() {}
bool Occluded(const Frame&, const Cmd&) { return false; }
void OcclusionFlush() {}
#endif
// ---- Partículas suaves em meia resolução (C-meia, padrão no Vulkan; NIER_HALF_PARTICLES=0 desliga, =1 liga no GL)
// A névoa/fumaça da abertura cobre a tela até 23 vezes por quadro (5,4 Mpx a 640x360): na Mali-G31 MP1 só o
// preenchimento passa de 13 ms. Desenhos seguidos com mistura "over", sem gravar profundidade e que leem a
// profundidade da cena (textura de formato 22 = partícula suave: o próprio PS apaga a névoa atrás da geometria)
// vão para um alvo de 1/2 x 1/2 limpo em (0,0,0,1): cor pré-multiplicada e transmitância no alfa. A composição
// é um desenho só: cena*alfa + cor. Desenhos "over" sem profundidade gravada no meio do lote (faíscas, sem leitura
// de profundidade) são adiados para depois da composição; qualquer outro comando fecha o lote.
bool g_halfRoute = false;
struct HalfState { Target t; bool active = false; uint64_t key = 0; GLuint mainFbo = 0, mainDepth = 0; int mw = 0, mh = 0; uint32_t batches = 0, draws = 0, deferred = 0; } g_half;
// Composição com aumento guiado pela profundidade: onde as 4 amostras de 1/2 vizinhas têm a profundidade da cena
// parecida com a do pixel, bilinear; na borda (cano/fio fino na frente da névoa) fica a amostra de profundidade
// mais próxima — sem isso a névoa vaza por cima de objetos de 1-2 px.
GLuint g_halfProg = 0; GLint g_halfSize = -1, g_halfT = -1, g_halfZ = -1;
GLuint CompileShader(GLenum type, const char* src, const char* label);
void CreateHalfComposite() {
  const char* vs = "attribute vec2 p;\nvarying vec2 uv;\nvoid main(){ uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
  const char* fs =
      "precision highp float;\n"
      "varying vec2 uv;\n"
      "uniform sampler2D T0;\n"
      "uniform sampler2D T1;\n"
      "uniform vec4 hs;\n"
      "void main(){\n"
      "  float dc = texture2D(T1, uv).r;\n"
      "  vec2 hp = uv * hs.zw - 0.5;\n"
      "  vec2 b = floor(hp);\n"
      "  vec2 u0 = (b + 0.5) * hs.xy;\n"
      "  vec2 u1 = u0 + hs.xy;\n"
      "  float d00 = texture2D(T1, u0).r;\n"
      "  float d10 = texture2D(T1, vec2(u1.x, u0.y)).r;\n"
      "  float d01 = texture2D(T1, vec2(u0.x, u1.y)).r;\n"
      "  float d11 = texture2D(T1, u1).r;\n"
      "  float e00 = abs(d00 - dc);\n"
      "  float e10 = abs(d10 - dc);\n"
      "  float e01 = abs(d01 - dc);\n"
      "  float e11 = abs(d11 - dc);\n"
      "  float mx = max(max(e00, e10), max(e01, e11));\n"
      "  vec2 q = u0;\n"
      "  float m = e00;\n"
      "  if (e10 < m) { m = e10; q = vec2(u1.x, u0.y); }\n"
      "  if (e01 < m) { m = e01; q = vec2(u0.x, u1.y); }\n"
      "  if (e11 < m) { m = e11; q = u1; }\n"
      "  vec2 su = mx < 0.0015 ? uv : q;\n"
      "  gl_FragColor = texture2D(T0, su);\n"
      "}\n";
  GLuint v = CompileShader(GL_VERTEX_SHADER, vs, "meia-v"), f = CompileShader(GL_FRAGMENT_SHADER, fs, "meia-f");
  g_halfProg = glCreateProgram();
  glAttachShader(g_halfProg, v); glAttachShader(g_halfProg, f);
  glBindAttribLocation(g_halfProg, 0, "p");
  glLinkProgram(g_halfProg);  // LEVE_OK: uma vez
  glDeleteShader(v); glDeleteShader(f);
  g_halfSize = glGetUniformLocation(g_halfProg, "hs");
  g_halfT = glGetUniformLocation(g_halfProg, "T0");
  g_halfZ = glGetUniformLocation(g_halfProg, "T1");
  glUseProgram(g_halfProg);
  glUniform1i(g_halfT, 0);
  glUniform1i(g_halfZ, 1);
  InvalidateGl();
}
std::vector<size_t> g_halfDeferred;
// Lote = desenhos suaves seguidos (com os "over" sem profundidade no meio). Cada lote do quadro tem uma etiqueta de
// cobertura (consulta de oclusão no nxgl); a meia resolução só compensa com muita área (composição + recarga do
// alvo ~1,4 ms na Mali-G31; a mistura em tela cheia mediu ~3 ms por tela no .132): liga com mais de 1,2 tela de pixels, desliga abaixo de 3,5 (histerese).
struct HalfRun { bool half = false; };
HalfRun g_halfRuns[16];
bool g_runOpen = false, g_runHalf = false; int g_runIdx = 0; uint64_t g_runKey = 0;
bool g_covFrame = false;  // a cobertura é medida 1 quadro em 8 (consulta de oclusão por desenho custa ~1 ms na Mali)
bool HalfParticlesOn() {
  static const bool on = [] {
    const char* e = std::getenv("NIER_HALF_PARTICLES");
#ifdef NIER_RENDER_VULKAN
    return !e || *e != '0';
#else
    return e && *e == '1';
#endif
  }();
  return on;
}
bool HalfOverNoZ(const Frame& f, const Cmd& c) {
  if (c.kind != Kind::Draw || c.up || !c.ps) return false;
  const uint8_t* st = f.blob.data() + c.state;
  static const bool dbg = std::getenv("NIER_HALF_DEBUG") != nullptr;
  return BE32(Field(st, kBlendControl)) == 0x00010706 && !(BE32(Field(st, kDepthControl)) & 4) && (BE32(Field(st, 0x28DC)) & 15) == 7;  // RGB: o alfa da cena não muda (a composição o preserva)
}
bool HalfSoft(const Frame& f, const Cmd& c) {
  if (!HalfOverNoZ(f, c)) return false;
  const uint8_t* st = f.blob.data() + c.state;
  for (int t = 0; t < 32; ++t)
    if (c.ps->textureMask & (1u << t)) {
      auto tf = xenos::DecodeFetch(Field(st, kFetchConstants + 24 * t));
      if (tf.format == 22 && g_depthAlias.count(TexKey(tf))) return true;
    }
  return false;
}
void HalfBegin(Target& main) {
  const int w = std::max(1, main.w / 2), h = std::max(1, main.h / 2);
  if (!g_half.active) {
    if (g_half.t.w != w || g_half.t.h != h || !g_half.t.fbo) CreateTarget(g_half.t, w, h, false);
    g_half.mainFbo = main.fbo; g_half.mainDepth = main.depth; g_half.mw = main.w; g_half.mh = main.h;
    BindFbo(g_half.t.fbo);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(1, 1, 1, 1); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    g_gl.fixedValid = false;
    g_half.active = true; ++g_half.batches;
  }
  BindFbo(g_half.t.fbo);
  g_vpScale = float(g_half.t.w) / float(main.w);
  ++g_half.draws;
}
void ReplayDraw(const Frame& f, const Cmd& c, const Redirect& rd);
void HalfFlush(const Frame& f) {
  if (!g_half.active) return;
  g_half.active = false; g_vpScale = 1.0f;
  BindFbo(g_half.mainFbo);
  glViewport(0, 0, g_half.mw, g_half.mh);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glColorMask(1, 1, 1, 0);  // o alfa da cena (metadados de HDR) fica
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_ONE, GL_SRC_ALPHA, GL_ZERO, GL_ONE);
  glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
  g_gl.fixedValid = false;
  static const bool bilinear = std::getenv("NIER_HALF_BILINEAR") != nullptr;
  if (!bilinear && g_half.mainDepth && g_depthTexture) {
    if (!g_halfProg) CreateHalfComposite();
    UseProgram(g_halfProg);
    BindTexture(0, g_half.t.texture);
    BindTexture(1, g_half.mainDepth);
    glUniform4f(g_halfSize, 1.0f / float(g_half.t.w), 1.0f / float(g_half.t.h), float(g_half.t.w), float(g_half.t.h));
  } else {
    UseProgram(g_blitProgram);
    BindTexture(0, g_half.t.texture);
    glUniform4f(g_blitRect, 1.0f, 1.0f, 0.0f, 0.0f);
    glUniform1f(g_blitFlip, 0.0f);
  }
  glBindBuffer(GL_ARRAY_BUFFER, g_blitBuffer);
  SetAttribs(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  static const bool dbg = std::getenv("NIER_HALF_DEBUG") != nullptr;
  if (dbg) std::fprintf(stderr, "[nier-meia] lote: %u desenhos, %zu adiados\n", g_half.draws, g_halfDeferred.size());
  g_half.draws = 0;
  std::vector<size_t> later; later.swap(g_halfDeferred);
  for (size_t i : later) ReplayDraw(f, f.cmds[i], i < g_redirects.size() ? g_redirects[i] : Redirect{});
}
void RunOpen(uint64_t key) {
  g_runOpen = true; g_runKey = key;
  const int k = std::min(g_runIdx, 15);
  HalfRun& r = g_halfRuns[k];
#ifdef NIER_RENDER_VULKAN
  const int64_t cov = nxgl::Coverage(k);
  if (cov >= 0) {
    const double area = double(Scale() * 1280.0f) * double(Scale() * 720.0f);
    const double full = r.half ? double(cov) * 4.0 : double(cov);  // medida no alvo de 1/2 x 1/2
    static const double on = std::getenv("NIER_HALF_ON") ? std::atof(std::getenv("NIER_HALF_ON")) : 1.2;  // medido no .132: mistura em tela cheia ~3 ms por tela de pixels; meia = 0,75 + ~1,4 fixo
    static const double off = std::getenv("NIER_HALF_OFF") ? std::atof(std::getenv("NIER_HALF_OFF")) : 0.8;
    r.half = r.half ? full > off * area : full > on * area;
    static const bool dbg = std::getenv("NIER_HALF_DEBUG") != nullptr;
    if (dbg) { static int n = 0; if (n++ % 30 == 0) std::fprintf(stderr, "[nier-meia] lote %d: cobertura %.0f px (%.2f telas) -> %s\n", k, full, full / area, r.half ? "meia" : "cheia"); }
  }
  static const bool always = std::getenv("NIER_HALF_SEMPRE") != nullptr;
  if (always) r.half = true;
  nxgl::SetCoverageTag(g_covFrame ? k : -1);
#endif
  g_runHalf = r.half;
}
void RunClose(const Frame& f) {
  if (!g_runOpen) return;
#ifdef NIER_RENDER_VULKAN
  nxgl::SetCoverageTag(-1);
#endif
  if (g_runHalf) HalfFlush(f);
  g_runOpen = false; g_runHalf = false; ++g_runIdx;
}
void ReplayDraw(const Frame& f, const Cmd& c, const Redirect& rd) {
  const uint8_t* state = f.blob.data() + c.state;
  const bool profile = GlProfile();
  auto previous = profile ? Clock::now() : Clock::time_point{};
  auto recordPhase = [&](double& total) {
    if (profile) {
      const auto now = Clock::now();
      total += Ms(previous, now);
      previous = now;
    }
  };
  for (auto& r : g_drawRemap) r.reset();  // só UploadVertexTextures liga um remapeamento para ESTE desenho
  for (auto& u : g_transientUsed) u = false;  // idem para os streams deformados na CPU
  if (rd.skip) return;  // nível de bloom mantido do quadro anterior
  Target& drawTarget = rd.key ? DirectTarget(rd.key, rd.w, rd.h) : CurrentTarget(state);
  if (rd.key && rd.passStart) if (auto it = g_targets.find(TargetKeyOf(state)); it != g_targets.end() && !it->second.pendingClears.empty()) ApplyPendingClear(it->second, drawTarget.fbo, drawTarget.w, drawTarget.h, rd.scale);
  if (g_halfRoute) HalfBegin(drawTarget);
  if (rd.key) { ++g_directDraws; if (rd.passStart) drawTarget.from3D = false; if (!c.up) drawTarget.from3D = true; }
  g_drawTargetW = drawTarget.w; g_drawTargetH = drawTarget.h;
  if (!c.up) drawTarget.drew3DFrame = g_frames.load();
  recordPhase(g_pTarget);
  ApplyFixedState(state, rd.scale);
  if (g_halfRoute) {  // over -> cor pré-multiplicada + transmitância no alfa (composição: dst*a + cor)
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    g_gl.blend = 0xFFFFFFFFu;  // o próximo desenho normal reaplica a mistura
  }
  static bool flat3d = std::getenv("NIER_FLAT_3D") != nullptr;  // diagnóstico: 3D em vermelho sólido
  static bool keepAlphaTest = std::getenv("NIER_ALPHA_TEST_SEMPRE") != nullptr;  // diagnóstico: variante única
  uint32_t colorControl = BE32(Field(state, kColorControl));
  int skinIdx = -1, skinW = -1;
  int skinConst = SkinInputs(c, skinIdx, skinW, nullptr, nullptr);
  const RelSkinInfo& relInfo = RelSkinFor(c.vs);
  int relBase = -1;
  if (relInfo.ok) { int ri, rw; std::vector<int> rp, rd; if (RelSkinInputs(c, relInfo, ri, rw, rp, rd)) relBase = relInfo.base; }
  // diagnóstico NIER_DIAG_VS=<hex dos 6 primeiros dígitos do VS>: só esse VS, em vermelho, sem profundidade nem cull
  static const char* diagVs = std::getenv("NIER_DIAG_VS");
  bool diag = false;
  if (diagVs) { char b[20]; std::snprintf(b, sizeof b, "%016llX", (unsigned long long)c.vs->key); diag = std::strncmp(b, diagVs, std::strlen(diagVs)) == 0; if (!diag && !c.up) return; }
  static bool diagFlat = !std::getenv("NIER_DIAG_PS"), diagDepth = std::getenv("NIER_DIAG_DEPTH") != nullptr;
  const bool personagem = skinConst > 0 || relBase >= 0;
  if (g_abMode == 10 && personagem) return;  // AB: personagens (skinning na CPU) fora
  uint64_t gammaCh = TextureGammaChannels(Field(state, kFetchConstants), c.ps->textureMask);
  const uint32_t hdrCh = HdrTextureChannels(Field(state, kFetchConstants), c.ps->textureMask);
  uint64_t gammaTex = 0;  // unidades cuja gama vai numa textura já decodificada (Vulkan) em vez do shader
#ifdef NIER_RENDER_VULKAN
  for (unsigned u = 0; u < 16; ++u) if (((gammaCh >> (4 * u)) & 15) && !(hdrCh & (1u << u))) gammaTex |= 15ull << (4 * u);
  static const bool gammaInShader = std::getenv("NXGL_GAMMA_SHADER") != nullptr;
  if (gammaInShader) gammaTex = 0;
#endif
  g_programDeferable = !c.up && !rd.key && g_drawClassCurrent == 0;
  Program* p = ProgramFor(c.vs, c.ps, (flat3d || (diag && diagFlat) || g_abMode == 4 || (g_abMode == 13 && personagem)) && !c.up, keepAlphaTest || (colorControl & 8), skinConst, relBase, gammaCh & ~gammaTex, hdrCh, g_abMode == 14 && personagem);
  if (!c.up && g_drawClassCurrent == 0 && !c.ps->constMap.empty() && c.ps->constMap[0] == 0) { const uint8_t* pc = Field(state, kPixelConstants); g_expPc0[0] = BEF(pc); g_expPc0[1] = BEF(pc + 4); g_expPc0[2] = BEF(pc + 8); }
  if (c.up && BE32(Field(state, kBlendControl)) == 0x00010706 && c.ps->textureMask == 1 && c.inputCount >= 3) {
    auto t0 = xenos::DecodeFetch(Field(state, kFetchConstants));
    if (t0.width == 1 && t0.height == 1) {
      ++g_barCount; g_barFmt = t0.format;
      const float* v = reinterpret_cast<const float*>(f.blob.data() + c.inputs[2]);
      if (c.inputs[2]) for (int k = 0; k < 4; ++k) g_barColor[k] = v[k];
      thread_local std::vector<uint8_t> px1;
      g_barDecoded = xenos::DecodeLevel0(Physical, t0, px1) && px1.size() >= 4;
      if (g_barDecoded) std::memcpy(g_barTexel, px1.data(), 4);
    }
  }
  { static bool diagRes = std::getenv("NIER_DIAG_RESOLVE") != nullptr;  // PC0 (exposição) dos PS que o leem, a cada 300 quadros
    if (diagRes && g_frames.load() % 300 == 0) { static uint64_t lastF = ~0ull; static int n = 0; if (lastF != g_frames.load()) { lastF = g_frames.load(); n = 0; }
      const uint8_t* pc = Field(state, kPixelConstants);
      if (n < 6 && !c.ps->constMap.empty() && c.ps->constMap[0] == 0) { ++n; std::fprintf(stderr, "[nier-pc0] quadro %llu ps %016llX up %d PC0 %.4g %.4g %.4g %.4g\n", (unsigned long long)g_frames.load(), (unsigned long long)c.ps->key, int(c.up), BEF(pc), BEF(pc + 4), BEF(pc + 8), BEF(pc + 12)); } } }
  if (diag) { if (!diagDepth) glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glColorMask(1, 1, 1, 1); g_gl.fixedValid = false; }
  if (!p) { if (!g_programDeferable) Skip("programa não compilou/linkou"); return; }
  g_skinPx = 0;
  if (!c.up && !diag && SkinOffscreen(f, c, *p, state)) return;
  UseProgram(p->id);
  if (relBase >= 0) ConsumeSkinJob(f, c);
  UploadConstants(p->vc, p->vcCount, Field(state, kVertexConstants), c.vs, p->lastVc, p->vcSeq);
  UploadConstants(p->pc, p->pcCount, Field(state, kPixelConstants), c.ps, p->lastPc, p->pcSeq);
  if (p->lastBools.size() != p->bools.size()) p->lastBools.assign(p->bools.size(), -1);
  for (size_t i = 0; i < p->bools.size(); ++i) {
    auto [b, loc] = p->bools[i];
    int8_t v = int8_t((BE32(Field(state, kBoolConstants + 4 * (b >> 5))) >> (b & 31)) & 1);
    if (p->lastBools[i] != v) { p->lastBools[i] = v; glUniform1i(loc, v); }
  }
  if (p->alphaFunc >= 0) { int af = (colorControl & 8) ? int(colorControl & 7) : 7; if (af != p->lastAlphaFunc) { p->lastAlphaFunc = af; glUniform1i(p->alphaFunc, af); } }
  if (p->alphaRef >= 0) { float ar = BEF(Field(state, 0x2904)); if (ar != p->lastAlphaRef) { p->lastAlphaRef = ar; glUniform1f(p->alphaRef, ar); } }
  if (p->lastSizes.size() != p->samplers.size()) p->lastSizes.assign(p->samplers.size(), {-1.f, -1.f});
  if (!p->vtf.empty()) UploadVertexTextures(f, c, *p, state);
  int unit = 0;
  for (auto [slot, sizeLoc] : p->samplers) {
    const uint8_t* fetch = Field(state, kFetchConstants + 24 * slot);
    auto t = xenos::DecodeFetch(fetch);
    // Heurística (07/11): a tela resolvida alimenta desenhos não-UP e também UP quando a origem recebeu
    // desenho 3D no quadro (composição da cena). Tela de UI pura vem da memória do guest (menus sem faixas).
    static bool resolvedInUi = std::getenv("NIER_RESOLVED_IN_UI") != nullptr;
    ActiveUnit(unit);  // TextureFor pode enviar a textura: liga na unidade certa
    auto sampled=t;
    if(p->lod.index>=0 && (p->lod.samplers&(1u<<slot))) {
      float lod=BEF(Field(state,kVertexConstants+16*p->lod.index+4*p->lod.component));
      if(std::isfinite(lod)&&lod>=0&&lod<=15&&std::fabs(lod-std::round(lod))<0.001f){unsigned level=unsigned(std::round(lod));auto view=t;view.width=std::max(1u,t.width>>level);view.height=std::max(1u,t.height>>level);if(g_resolved.count(TexKey(view)))sampled=view;}
    }
    const uint32_t gammaMask = (gammaTex & (15ull << (4 * unit))) ? uint32_t((gammaCh >> (4 * unit)) & 15) : 0;
    uint8_t filters = 255;
#ifdef NIER_RENDER_VULKAN
    static const bool guestFilters = std::getenv("NIER_LEGACY_FILTERS") == nullptr;
    const unsigned instruction = p->filterInstructions[slot];
    // Depth, HDR and resolve views keep their own sampling path. Missing or
    // conflicting instruction modes retain the historical behavior.
    if (guestFilters && instruction < 64 &&
        (sampled.format == xenos::kDXT1 || sampled.format == xenos::kDXT3 ||
         sampled.format == xenos::kDXT5 || sampled.format == xenos::kCTX1 || sampled.format == xenos::k8888)) {
      unsigned mode = 0;
      for (unsigned shift : {0u,2u,4u}) {
        unsigned f = (instruction >> shift) & 3;
        mode |= (f == 3 ? (sampled.filter >> shift) & 3 : f) << shift;
      }
      if (!sampled.mipBase || !sampled.maxMip) mode = (mode & 15) | 32;
      if (sampled.minMip == 0) filters = uint8_t(mode);
    }
#endif
    const unsigned fetchType = BE32(fetch) & 3;
    const bool hasFetch = fetchType == 2 && g_abMode != 12;
    const bool audit = MaterialAudit();
    bool whiteFallback = !hasFetch;
    GLuint id = hasFetch ? TextureFor(sampled, !c.up || resolvedInUi, gammaMask, filters, audit ? &whiteFallback : nullptr) : White();
    if (audit && whiteFallback) {
      static std::set<std::tuple<GLuint, int, unsigned, uint32_t, uint32_t>> seen;
      if (seen.emplace(p->id, slot, fetchType, sampled.format, sampled.base).second)
        std::fprintf(stderr, "[nier-material] branco renderer programa=%u quadro=%llu slot=%d fetch=%u formato=%u endereço=%08x %ux%u\n",
                     p->id, static_cast<unsigned long long>(g_frames.load()), slot, fetchType,
                     sampled.format, sampled.base, sampled.width, sampled.height);
    }
    BindTexture(unit, id);
    if(size_t(unit)<p->hdr.size()&&p->hdr[unit].active){
      auto found=g_textures.find(GuestTextureView(sampled, false));
      if(found!=g_textures.end()){auto& tex=found->second;auto& u=p->hdr[unit];
        if(u.lastGain!=tex.hdrGain||u.lastBias!=tex.hdrBias){std::array<float,4> gain,bias;for(unsigned c=0;c<4;++c){gain[c]=std::sqrt(tex.hdrGain[c]*0.25f);bias[c]=tex.hdrBias[c]*0.25f;}glUniform4fv(u.gain,1,gain.data());glUniform4fv(u.bias,1,bias.data());u.lastGain=tex.hdrGain;u.lastBias=tex.hdrBias;}
      }
    }
    if (sizeLoc >= 0) {
      std::pair<float, float> sz{float(t.width), float(t.height)};
      if (p->lastSizes[unit] != sz) { p->lastSizes[unit] = sz; glUniform2f(sizeLoc, sz.first, sz.second); }
    }
    ++unit;
  }
  if (p->lutUnit >= 0 && c.ps->constMap.size() >= 3) {
    const uint8_t* pc1 = Field(state, kPixelConstants + 16 * c.ps->constMap[1]); const uint8_t* pc2 = Field(state, kPixelConstants + 16 * c.ps->constMap[2]);
    const float prm[5] = {BEF(pc1), BEF(pc1 + 4), BEF(pc1 + 8), BEF(pc1 + 12), BEF(pc2)};
    UpdateCompLut(prm);
    BindTexture(p->lutUnit, g_compLut);
    const float sc = g_compLutScale * float(kCompLutN - 1) / float(kCompLutN), off = 0.5f / float(kCompLutN);
    if (p->lutLast[0] != sc || p->lutLast[1] != off) { p->lutLast[0] = sc; p->lutLast[1] = off; glUniform2f(p->lutLoc, sc, off); }
  }
  recordPhase(g_pState);
  size_t indexOffset = 0;
  bool clustered = !ReferenceBuffers() && !g_bufferAuditReference && g_abMode != 6 && g_abMode != 7 && g_abMode != 9 && TryClusterDraw(c, *p, state);
  if (clustered) {
  } else if (!ReferenceBuffers() && !g_bufferAuditReference) {
    const auto& stream = g_streamSlots[g_frames.load() % g_streamSlots.size()];
    bool streamBound = false;
    for (uint32_t i = 0; i < c.inputCount; ++i) {
      if (g_transientUsed[i]) {  // stream deformado na CPU neste desenho (float4)
        GLuint& vbo = g_transient[g_frames.load() % 3][i];
        if (!vbo) glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo); streamBound = false;
        static std::map<GLuint, size_t> abSent;  // AB 16: sem reenviar (VBO do envio anterior, mesmo tamanho)
        const auto* pk = g_skinPacked[i];
        size_t bytes = pk ? pk->size() : g_skinOut[i]->size() * 4;
        if (!(g_abMode == 16 && abSent[vbo] == bytes))
          glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes), pk ? static_cast<const void*>(pk->data()) : static_cast<const void*>(g_skinOut[i]->data()), GL_STREAM_DRAW);
        abSent[vbo] = bytes;
        if (pk) glVertexAttribPointer(i, 4, GL_BYTE, GL_TRUE, 4, nullptr);
        else glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
        continue;
      }
      const auto& data = g_drawRemap[i] ? g_drawRemap[i] : c.vertexData[i];
      auto layout = data ? data->layout : buffers::Layout{};
      size_t offset = 0;
      if (g_drawRemap[i] || (c.residentInputs & (1u << i))) { BindSnapshot(GL_ARRAY_BUFFER, data); streamBound = false; }
      else {
        if (!streamBound) glBindBuffer(GL_ARRAY_BUFFER, stream.vertex);
        streamBound = true; offset = c.streamInputs[i];
      }
      glVertexAttribPointer(i, layout.components, layout.type, layout.normalized ? GL_TRUE : GL_FALSE,
                            layout.bytes, reinterpret_cast<void*>(offset));
    }
    SetAttribs(c.inputCount);  // cache de estado do C1 (só liga/desliga o que mudou)
    if (c.residentIndices) BindSnapshot(GL_ELEMENT_ARRAY_BUFFER, c.indexData);
    else { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, stream.index); indexOffset = c.streamIndices; }
  } else {
    glBindBuffer(GL_ARRAY_BUFFER, g_vertexBuffer);
    size_t bytes = size_t(c.vertexCount) * 16;
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes * c.inputCount), nullptr, GL_STREAM_DRAW);
    for (uint32_t i = 0; i < c.inputCount; ++i) {
      const void* source = f.blob.data() + c.inputs[i];
      static std::vector<float> reference;
      if (c.vertexData[i]) {
        const auto& data = *c.vertexData[i]; reference.resize(size_t(c.vertexCount) * 4);
        ConvertInput(data.input, data.raw.data(), data.endian, 0, c.vertexCount, reference.data());
        source = reference.data();
      }
      glBufferSubData(GL_ARRAY_BUFFER, GLintptr(bytes * i), GLsizeiptr(bytes), source);
      glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<void*>(bytes * i));
    }
    SetAttribs(c.inputCount);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_indexBuffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(c.indexCount * 2), c.indexData ? c.indexData->raw.data() : f.blob.data() + c.indices, GL_STREAM_DRAW);
  }
  recordPhase(g_pBuffers);
  g_indicesDrawn += c.indexCount;
  if (DiagOsso() && c.vs->textureMask) {  // diagnóstico: desenhos com ossos (VTF), caminho e 1º vértice
    static std::set<std::pair<uint64_t, uint32_t>> seenSkin;
    if (seenSkin.insert({c.vs->key, c.vertexCount}).second && seenSkin.size() < 400) {
      std::string d; char b[128];
      for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
        const auto& in = c.vs->inputs[i]; float fv[4];
        std::snprintf(b, sizeof b, " a%u:f%u%s", i, in.format, in.isInteger ? "i" : ""); d += b;
        if (c.vertexCount && FirstVertex(c.vertexData[i], fv)) { std::snprintf(b, sizeof b, "(%.3g,%.3g,%.3g,%.3g)", fv[0], fv[1], fv[2], fv[3]); d += b; }
      }
      int job = c.skinJob;
      auto tf = xenos::DecodeFetch(Field(state, kFetchConstants + 24 * __builtin_ctz(c.vs->textureMask)));
      std::fprintf(stderr, "[nier-osso] vs %016llX ps %016llX vtx %u idx %u tex %u fmt %u w %u skinConst %d job %d ok %d%s\n", (unsigned long long)c.vs->key, (unsigned long long)c.ps->key, c.vertexCount, c.indexCount, c.vs->textureMask, unsigned(tf.format), tf.width, skinConst, job, job >= 0 && size_t(job) < f.skinJobs.size() ? int(f.skinJobs[size_t(job)]->done.load() && f.skinJobs[size_t(job)]->ok) : -1, d.c_str());
    }
  }
  if (p->dynIndex && DiagOsso()) {  // diagnóstico: uma linha por VS com índice dinâmico, formatos dos atributos
    static std::set<uint64_t> seen;
    if (seen.insert(c.vs->key).second) {
      std::string d; char b[96];
      for (uint32_t i = 0; i < c.inputCount && i < c.vs->inputs.size(); ++i) {
        const auto& in = c.vs->inputs[i]; float fv[4]; std::vector<float> tmp; const std::vector<float>* v = nullptr; if (c.vertexCount && FirstVertex(c.vertexData[i], fv)) { tmp.assign(fv, fv + 4); v = &tmp; }
        std::snprintf(b, sizeof b, " a%u:f%u%s%s", i, in.format, in.isInteger ? "i" : "", in.isSigned ? "s" : ""); d += b;
        if (v && c.vertexCount) { std::snprintf(b, sizeof b, "(%.3g,%.3g,%.3g,%.3g)", (*v)[0], (*v)[1], (*v)[2], (*v)[3]); d += b; }
      }
      std::fprintf(stderr, "[nier-dyn] vs %016llX vtx %u idx %u%s\n", (unsigned long long)c.vs->key, c.vertexCount, c.indexCount, d.c_str());
    }
  }
  if (p->dynIndex) { ++g_relDraws; g_relVertices += c.vertexCount; g_relIndices += c.indexCount; }
  if (GlProfile()) g_topDraws.push_back({c.indexCount, c.vertexCount, c.prim, g_drawClassCurrent, uint32_t(c.vs->key >> 40), uint32_t(c.ps->key >> 40), p->vsOps});
  static bool diagVtx = std::getenv("NIER_DIAG_VTX") != nullptr;  // vértices por VS (custo da GP: faixa x VS)
  if (diagVtx) { g_vtxByVs[c.vs->key].first += c.vertexCount; g_vtxByVs[c.vs->key].second += c.indexCount; g_vtxOps[c.vs->key] = p->vsOps; }
  const bool abScissor = g_abMode == 5 || (g_abMode == 15 && (skinConst > 0 || relBase >= 0));
  if (abScissor) { glEnable(GL_SCISSOR_TEST); glScissor(0, 0, 1, 1); }
  GLsizei abCount = GLsizei(c.indexCount);
  GLenum drawMode = c.mode;
  if (!clustered && !c.up && !ReferenceBuffers() && !g_bufferAuditReference) if (uint32_t n = BindIndexLod(c, g_skinPosInput, g_skinPx, BE32(Field(state, kBlendControl)) == 0x00010001, indexOffset)) { abCount = GLsizei(n); drawMode = GL_TRIANGLES; }
  if (g_abMode == 7 && g_drawClassCurrent == 0 && c.mode == GL_TRIANGLES) abCount = GLsizei((c.indexCount / 2) / 3 * 3);
  if (!clustered && !(g_abMode == 6 && g_drawClassCurrent == 0))
    glDrawElements(drawMode, abCount, GL_UNSIGNED_SHORT, reinterpret_cast<void*>(indexOffset));
  if (abScissor) glDisable(GL_SCISSOR_TEST);
  recordPhase(g_pDraw);
}

uint64_t TargetKeyOf(const uint8_t* state) {
  uint32_t surface = BE32(Field(state, kSurfaceInfo)), color = BE32(Field(state, kColorInfo));
  return uint64_t(color & 0xF0FFF) << 16 | (surface & 0x3FFF);
}
// Janela do Resolve em unidades do guest: retângulo (left, top, right, bottom) ou o tamanho do destino.
void ResolveRect(const Cmd& c, const xenos::TextureFetch& t, int& x0, int& y0, int& w, int& h) {
  if (c.hasRect) { x0 = c.rect[0]; y0 = c.rect[1]; w = c.rect[2] - c.rect[0]; h = c.rect[3] - c.rect[1]; }
  else { x0 = 0; y0 = 0; w = int(t.width); h = int(t.height); }
}
// Pré-passagem do quadro (C1-G0): descobre os passes cujo Resolve cobre exatamente um destino menor que o alvo,
// a partir de (0,0), com todos os desenhos do passe dentro desse retângulo; esses desenhos vão direto ao FBO
// do destino e o Resolve vira apenas marcação. Dois Resolve seguidos do mesmo alvo sem desenho entre eles
// cancelam o redirecionamento (o segundo precisaria do conteúdo no alvo).
std::vector<uint8_t> g_resolveDirect;
// Resolve de tela cheia seguido de mais desenho no MESMO alvo (nuvens/partículas sobre a cena resolvida): o alvo
// precisa manter o conteúdo, então esse Resolve copia por blit (1 passe) em vez de trocar o FBO e limpar.
std::vector<uint8_t> g_resolveKeep;
// C1-G3 (desempenho do desenho na Mali): classe de cada desenho e ordem de execução do quadro.
// 0 cor, 1 sombra (alvo só com Resolve de profundidade), 2 pré-passe de profundidade (máscara de cor 0 +
// escrita de profundidade num alvo de cor), 3 pós (UP / passe direto).
std::vector<uint8_t> g_drawClass;
std::vector<size_t> g_order;

// Desenho que regrava o alvo inteiro: quad/triângulo de tela cheia, sem mistura, máscara de cor completa, sem teste de
// alfa, profundidade desligada ou "sempre", viewport do alvo todo e posições cobrindo o espaço de recorte.
bool FullOverwrite(const Frame& f, const Cmd& n) {
  const uint8_t* st = f.blob.data() + n.state;
  if (BE32(Field(st, kBlendControl)) != 0x00010001 || (BE32(Field(st, 0x28DC)) & 15) != 15 || (BE32(Field(st, kColorControl)) & 8)) return false;
  const uint32_t depth = BE32(Field(st, kDepthControl));
  if ((depth & 2) && ((depth >> 4) & 7) != 7) return false;
  if (n.vertexCount != 4 && n.vertexCount != 3) return false;
  const float xs = std::fabs(BEF(Field(st, kViewport))), xo = BEF(Field(st, kViewport + 4)), ys = std::fabs(BEF(Field(st, kViewport + 8))), yo = BEF(Field(st, kViewport + 12));
  const uint32_t pitch = std::max<uint32_t>(BE32(Field(st, kSurfaceInfo)) & 0x3FFF, 1);
  if (xo - xs > 0.5f || yo - ys > 0.5f || xo + xs < float(pitch) - 0.5f || yo + ys < 719.5f) return false;
  float v[16];
  if (n.up) { if (!n.inputCount || !n.inputs[0]) return false; std::memcpy(v, f.blob.data() + n.inputs[0], sizeof(float) * 4 * n.vertexCount); }
  else { if (!n.inputCount || !n.vertexData[0]) return false; const auto& d = *n.vertexData[0]; if (!ConvertInput(d.input, d.raw.data(), d.endian, 0, n.vertexCount, v)) return false; }
  float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
  for (uint32_t q = 0; q < n.vertexCount; ++q) for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], v[4 * q + k]); hi[k] = std::max(hi[k], v[4 * q + k]); }
  if (n.vertexCount == 3) return lo[0] <= -0.999f && lo[1] <= -0.999f && hi[0] >= 2.999f && hi[1] >= 2.999f ? true : (lo[0] <= -2.999f || lo[1] <= -2.999f) && hi[0] >= 0.999f && hi[1] >= 0.999f;
  return lo[0] <= -0.999f && lo[1] <= -0.999f && hi[0] >= 0.999f && hi[1] >= 0.999f;
}
bool SamplesShadowMap(const uint8_t* state, const GuestShader* shader) {
  for (uint32_t mask = shader ? shader->textureMask : 0; mask; mask &= mask - 1) {
    unsigned unit = std::countr_zero(mask);
    auto t = xenos::DecodeFetch(Field(state, kFetchConstants + 24 * unit));
    if (t.format == xenos::k248 && t.width == t.height && t.width >= 1024) return true;
  }
  return false;
}

void PlanDirectPasses(const Frame& f) {
  g_redirects.assign(f.cmds.size(), Redirect{});
  g_resolveDirect.assign(f.cmds.size(), 0);
  g_resolveKeep.assign(f.cmds.size(), 0);
  for (size_t i = 0; i < f.cmds.size(); ++i) {
    const Cmd& c = f.cmds[i];
    if (c.kind != Kind::Resolve || (c.flags & 4)) continue;
    // An inline color clear belongs to the source after its color was resolved.
    // The next water draw and depth resolve still use the terrain depth there.
    if (c.flags & 0x300) {
      if (c.fetch != SIZE_MAX && (c.flags & 0x300) == 0x100) g_resolveKeep[i] = 2;
      continue;
    }
    uint64_t srcKey = TargetKeyOf(f.blob.data() + c.state);
    for (size_t j = i + 1; j < f.cmds.size(); ++j) {
      const Cmd& n = f.cmds[j];
      if (n.kind == Kind::Skip) continue;
      if (TargetKeyOf(f.blob.data() + n.state) != srcKey) continue;
      if (n.kind == Kind::Resolve && ((n.flags & 4) || !(n.flags & 0x300))) continue;  // profundidade ou 2º destino da mesma cena
      static bool noKeep = std::getenv("NIER_NO_KEEP") != nullptr;  // A/B
      // continua desenhando por cima: manter conteúdo — menos quando o próximo desenho é um quad de tela cheia opaco
      // (pós-processo em pingue-pongue: lê a cópia e regrava o alvo inteiro): aí a troca de textura basta, sem cópia.
      static bool noOver = std::getenv("NIER_NO_OVERWRITE_ALIAS") != nullptr;  // A/B
      if (n.kind == Kind::Draw && !noKeep) g_resolveKeep[i] = (noOver || !FullOverwrite(f, n)) ? 1 : 2;  // 2 = troca só a cor
      if (n.kind == Kind::Resolve && n.fetch == SIZE_MAX && !noKeep) {
        const uint32_t clear = n.flags & 0x300;
        // A color-only clear allows swapping color but the following water and
        // translucent meshes must still test the scene's original depth.
        if (n.hasRect || clear == 0x200) g_resolveKeep[i] = 1;
        else if (clear == 0x100) g_resolveKeep[i] = 2;
      }
      break;
    }
  }
  static bool off = std::getenv("NIER_NO_DIRECT_RESOLVE") != nullptr;
  std::map<uint64_t, std::vector<size_t>> open;  // alvo -> desenhos desde o último Resolve desse alvo
  float s = Scale();
  for (size_t i = 0; !off && i < f.cmds.size(); ++i) {
    const Cmd& c = f.cmds[i];
    if (c.kind == Kind::Draw) { open[TargetKeyOf(f.blob.data() + c.state)].push_back(i); continue; }
    if (c.kind != Kind::Resolve) continue;
    const uint8_t* state = f.blob.data() + c.state;
    uint64_t srcKey = TargetKeyOf(state);
    auto& draws = open[srcKey];
    if (c.flags & 4) continue;  // Resolve de profundidade: não fecha o passe nem redireciona
    // A redirected pass has a separate depth attachment.
    if (c.fetch != SIZE_MAX && !draws.empty() && (c.flags & 0x300) != 0x100) {
      auto t = xenos::DecodeFetch(f.blob.data() + c.fetch);
      int x0, y0, w, h; ResolveRect(c, t, x0, y0, w, h);
      uint32_t guestPitch = std::max<uint32_t>(BE32(Field(state, kSurfaceInfo)) & 0x3FFF, 1);
      bool smaller = t.width < guestPitch || t.height < 720;
      bool ok = x0 == 0 && y0 == 0 && w == int(t.width) && h == int(t.height) && smaller && t.width >= 1 && t.height >= 1;
      // próximo comando do mesmo alvo não pode ser outro Resolve sem desenho entre eles
      for (size_t j = i + 1; ok && j < f.cmds.size(); ++j) {
        const Cmd& n = f.cmds[j];
        if (n.kind == Kind::Skip) continue;
        uint64_t k = TargetKeyOf(f.blob.data() + n.state);
        if (k != srcKey) continue;
        if (n.kind == Kind::Resolve) ok = false;
        break;
      }
      for (size_t d : draws) {
        if (!ok) break;
        const uint8_t* st = f.blob.data() + f.cmds[d].state;
        float xs = std::fabs(BEF(Field(st, kViewport))), xo = BEF(Field(st, kViewport + 4));
        float ys = std::fabs(BEF(Field(st, kViewport + 8))), yo = BEF(Field(st, kViewport + 12));
        if (xo - xs < -0.5f || yo - ys < -0.5f || xo + xs > w + 0.5f || yo + ys > h + 0.5f) ok = false;
      }
      if (ok) {
        uint64_t key = TexKey(t);
        float maskScale = 1.0f;
#ifdef NIER_RENDER_VULKAN
        static const float requested = [] {
          const char* v = std::getenv("NIER_SHADOW_MASK_SCALE");
          if (!v) return 1.0f;
          char* end = nullptr;
          const float scale = std::strtof(v, &end);
          return end != v && !*end && std::isfinite(scale) ? std::clamp(scale, 0.5f, 1.0f) : 1.0f;
        }();
        if (requested < 1.0f && t.format == xenos::k8 && t.width >= 256 &&
            std::any_of(draws.begin(), draws.end(), [&](size_t d) {
              auto& draw = f.cmds[d];
              return SamplesShadowMap(f.blob.data() + draw.state, draw.ps);
            })) maskScale = requested;
#endif
        int tw = std::max(1, int(t.width * s * maskScale)), th = std::max(1, int(t.height * s * maskScale));
        const bool skipThisFrame = false;
        for (size_t k = 0; k < draws.size(); ++k)
          g_redirects[draws[k]] = Redirect{key, tw, th, k == 0, skipThisFrame, maskScale};
        g_resolveDirect[i] = 1;
        ++g_directPasses;
        if (skipThisFrame) ++g_bloomSkips;
      }
    }
    draws.clear();
  }
  // ---- classes de desenho e ordem de execução
  g_drawClass.assign(f.cmds.size(), 0);
  std::map<uint64_t, uint8_t> keyKind;  // bit 1 = Resolve de cor, bit 2 = Resolve de profundidade
  for (const Cmd& c : f.cmds)
    if (c.kind == Kind::Resolve && c.fetch != SIZE_MAX) keyKind[TargetKeyOf(f.blob.data() + c.state)] |= (c.flags & 4) ? 2 : 1;
  for (size_t i = 0; i < f.cmds.size(); ++i) {
    const Cmd& c = f.cmds[i];
    if (c.kind != Kind::Draw) continue;
    const uint8_t* st = f.blob.data() + c.state;
    uint64_t key = TargetKeyOf(st);
    uint32_t mask = BE32(Field(st, 0x28DC)) & 15, depth = BE32(Field(st, kDepthControl));
    uint8_t cls = 0;
    if (!c.up && SamplesShadowMap(st, c.ps)) cls = 4;
    else if (c.up || g_redirects[i].key) cls = 3;
    else if (keyKind.count(key) && keyKind[key] == 2) cls = 1;
    else if (mask == 0 && (depth & 4)) cls = 2;
    g_drawClass[i] = cls;
  }
  g_order.clear(); g_order.reserve(f.cmds.size());
  for (size_t i = 0; i < f.cmds.size(); ++i) g_order.push_back(i);
  if (g_sortByProgram) {
    // corridas de desenhos opacos consecutivos (sem mistura, teste e escrita de profundidade, sem alpha test, mesmo
    // alvo, classe cor) ordenadas por programa: a ordem entre opacos só muda empates de profundidade
    auto opaque = [&](size_t i) {
      const Cmd& c = f.cmds[i];
      if (c.kind != Kind::Draw || g_drawClass[i] != 0) return false;
      const uint8_t* st = f.blob.data() + c.state;
      uint32_t depth = BE32(Field(st, kDepthControl));
      return BE32(Field(st, kBlendControl)) == 0x00010001 && (depth & 6) == 6 && !(BE32(Field(st, kColorControl)) & 8);
    };
    for (size_t i = 0; i < g_order.size();) {
      if (!opaque(i)) { ++i; continue; }
      uint64_t key = TargetKeyOf(f.blob.data() + f.cmds[i].state);
      size_t j = i + 1;
      while (j < g_order.size() && opaque(j) && TargetKeyOf(f.blob.data() + f.cmds[j].state) == key) ++j;
      if (j - i > 2) std::stable_sort(g_order.begin() + i, g_order.begin() + j, [&](size_t a, size_t b) {
        const Cmd& ca = f.cmds[a]; const Cmd& cb = f.cmds[b];
        if (ca.vs != cb.vs) return ca.vs < cb.vs;
        return ca.ps < cb.ps;
      });
      i = j;
    }
  }
}
// C1-I1: Resolve pequeno (cadeia de luminância 16→8→4→2, 8_8_8_8) volta para a memória do guest. Na Xbox o
// Resolve grava na memória e a CPU do jogo lê a média para a adaptação de exposição; sem isso o jogo lê lixo/zero e a
// exposição (PC0 da gameplay) sobe a ~1000 (tela branca). Só destinos ≤ NIER_READBACK_MAX texels (padrão 16).
// NIER_NO_READBACK=1 desliga (A/B).
void ReadbackSmallResolve(const Cmd& c, uint64_t srcKey, const xenos::TextureFetch& t, uint32_t level) {
  static bool off = std::getenv("NIER_NO_READBACK") != nullptr;
  static uint32_t maxTexels = std::getenv("NIER_READBACK_MAX") ? uint32_t(std::atoi(std::getenv("NIER_READBACK_MAX"))) : 16;
  if (off || t.width * t.height > maxTexels || t.format != xenos::k8888 || t.dimension != 1 || !t.tiled) return;
  // endereço do nível: L0 = base; L>=1 = mipBase + soma dos níveis 1..L-1 (32 bpp, tiled: linhas/colunas alinhadas a 32
  // texels, cada nível alinhado a 4 KB). Mips empacotados (cauda) ainda não: não grava.
  uint32_t addr = t.base;
  if (level > 0) {
    if (t.packedMips || !t.mipBase) return;
    auto pow2 = [](uint32_t n) { uint32_t p = 1; while (p < n) p <<= 1; return p; };
    uint32_t w0 = pow2(t.width << level), h0 = pow2(t.height << level);  // dimensões do nível 0 (t já está no nível)
    addr = t.mipBase;
    for (uint32_t k = 1; k < level; ++k) {
      uint32_t w = std::max(1u, w0 >> k), h = std::max(1u, h0 >> k);
      uint32_t bytes = ((w + 31) & ~31u) * ((h + 31) & ~31u) * 4;
      addr += (bytes + 4095) & ~4095u;
    }
  }
  // lê da ORIGEM do Resolve (quem tem o conteúdo agora: o alvo, ou o destino do alias/passe direto), no retângulo
  // do Resolve na escala interna. O destino GL pode não existir: ninguém amostra o 2x2 na GPU (só a CPU lê).
  auto st = g_targets.find(srcKey);
  if (st == g_targets.end()) return;
  const Target* holder = &st->second;
  int rx = 0, ry = 0;
  if (st->second.holder) { auto h = g_resolved.find(st->second.holder); if (h == g_resolved.end()) return; holder = &h->second; }
  else { int x0, y0, w, h; ResolveRect(c, t, x0, y0, w, h); float sc = Scale(); rx = int(x0 * sc); ry = int(y0 * sc); }
  struct { int w, h; } dimsT{std::max(1, int(t.width * Scale())), std::max(1, int(t.height * Scale()))};
  auto* tg = &dimsT;
  if (!holder->fbo || rx + tg->w > holder->w || ry + tg->h > holder->h) return;
  const uint32_t alignedW = (t.width + 31) & ~31u, alignedH = (t.height + 31) & ~31u;
  const uint32_t span = std::max(4096u, alignedW * alignedH * 4);
  // endereço do fetch está na faixa virtual 0xE0000000+ (o ponteiro do Lock da CPU é o mesmo, FEC21000): o físico
  // tem +0x1000 nessa faixa (PhysicalOf, mesma regra dos index buffers). Sem isso a CPU lia 4 KB adiante (zeros).
  uint8_t* dst = const_cast<uint8_t*>(Physical(addr, span));  // Physical já aplica PhysicalOf (25d293b do X1)
  if (!dst) return;
  const uint32_t tw = t.width, th = t.height; const int gw = tg->w, gh = tg->h;
  auto apply = [dst, span, tw, th, alignedW, gw, gh, level, addr](const uint8_t* px) {
    for (uint32_t y = 0; y < th; ++y) {
      int32_t rowBase = xenos::TiledOuter(int32_t(y), int32_t(alignedW), 2);
      for (uint32_t x = 0; x < tw; ++x) {
        uint32_t off = uint32_t(xenos::TiledInner(int32_t(x), int32_t(y), 2, rowBase));
        if (off + 4 > span) continue;
        uint32_t sx = x * uint32_t(gw) / tw, sy = y * uint32_t(gh) / th;
        const uint8_t* p = &px[(size_t(sy) * gw + sx) * 4];
        // A8R8G8B8 como a CPU do jogo lê (D1, 825A3668): bytes A, R, G, B
        uint8_t e[4] = {p[3], p[0], p[1], p[2]};
        static const char* force = std::getenv("NIER_READBACK_FORCE");  // diagnóstico: AARRGGBB fixo
        if (force) { uint32_t v = uint32_t(std::strtoul(force, nullptr, 16)); e[0] = uint8_t(v >> 24); e[1] = uint8_t(v >> 16); e[2] = uint8_t(v >> 8); e[3] = uint8_t(v); }
        std::memcpy(dst + off, e, 4);
      }
    }
    g_expRbLevel = level; g_expRbAddr = addr; ++g_expRbCount; { const uint8_t* p0 = &px[0]; g_expRb[0] = p0[3]; g_expRb[1] = p0[0]; g_expRb[2] = p0[1]; g_expRb[3] = p0[2]; }
    static bool diag = std::getenv("NIER_DIAG_RESOLVE") != nullptr;
    if (diag) { static uint64_t n = 0; if (n++ < 40 || n % 200 == 0) std::fprintf(stderr, "[nier-readback] nível %u %ux%u endereço %08X gl %dx%d texel0 RGBA %u %u %u %u\n", level, tw, th, addr, gw, gh, px[0], px[1], px[2], px[3]); }
  };
  BindFbo(holder->fbo);
#ifdef NIER_RENDER_VULKAN
  // Vulkan: sem esperar a GPU no meio do quadro; a exposição chega à memória do jogo 1-2 quadros depois (a CPU do
  // jogo faz a média temporal da exposição, o atraso não aparece). NIER_READBACK_SYNC=1 volta ao síncrono.
  static bool sync = std::getenv("NIER_READBACK_SYNC") != nullptr;
  if (!sync) { nxgl::ReadPixelsAsync(rx, ry, gw, gh, apply); return; }
#endif
  thread_local std::vector<uint8_t> px; px.resize(size_t(gw) * gh * 4);
  glReadPixels(rx, ry, gw, gh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());  // LEVE_OK: readback da luminância (exposição), ≤16 texels por Resolve
  apply(px.data());
}
void ReplayResolve(const Frame& f, const Cmd& c, bool direct, int keep = 0) {
  const uint8_t* state = f.blob.data() + c.state;
  uint64_t srcKey = TargetKeyOf(state);
  bool clears = c.flags & 0x300;
  float s = Scale();
  if (c.fetch != SIZE_MAX && !direct) {
    auto target = g_targets.find(srcKey);
    if (target != g_targets.end() && !target->second.pendingClears.empty())
      CurrentTarget(state, false);
  }
  if ((c.flags & 4) && c.fetch != SIZE_MAX) {
    // Resolve de profundidade: a textura fmt 22 passa a ser a textura de profundidade do FBO que tem a cena
    // (o próprio alvo, ou o destino do alias se a cor já foi resolvida antes).
    auto t = xenos::DecodeFetch(f.blob.data() + c.fetch);
    if (g_depthTexture) {
      auto srcIt = g_targets.find(srcKey);
      if (srcIt != g_targets.end()) {
        Target& src = srcIt->second;
        GLuint depth = src.holder && !src.holderColorOnly ? g_resolved[src.holder].depth : src.depth;
        if (depth) { g_depthAlias[TexKey(t)] = depth; g_depthKeep.insert(depth); }
      }
    }
  } else if (c.fetch != SIZE_MAX) {
    auto t = xenos::DecodeFetch(f.blob.data() + c.fetch);
    static bool diagResolve = std::getenv("NIER_DIAG_RESOLVE") != nullptr;  // Resolve pequenos (luminância/exposição?)
    if (diagResolve && t.width * t.height <= 256) {
      static std::set<uint64_t> seen;
      if (seen.insert(TexKey(t)).second && seen.size() < 64)
        std::fprintf(stderr, "[nier-resolve] pequeno: destino fmt %u %ux%u base %08X mipBase %08X pitch %u packed %d endian %u tiled %d; origem surf %08X color %08X flags %08X\n",
                     unsigned(t.format), t.width, t.height, t.base, t.mipBase, t.pitch, int(t.packedMips), t.endian, int(t.tiled), BE32(Field(state, kSurfaceInfo)), BE32(Field(state, kSurfaceInfo + 4)), c.flags);
    }
    static bool noCopy = std::getenv("NIER_NO_RESOLVE_COPY") != nullptr;  // diagnóstico
    uint64_t key = TexKey(t);
    if (direct) {
      // o passe já foi desenhado no FBO do destino (PlanDirectPasses); o alvo não recebe o conteúdo
      Target& src = g_targets[srcKey];
      src.holder = key; src.holderColorOnly = false;
      if (auto d = g_resolved.find(key); d != g_resolved.end()) DiscardDepth(d->second.fbo, d->second.depth);
    } else if (t.width >= 1 && t.height >= 1 && !noCopy) {
      ++g_resolveCopies;
      int x0, y0, w, h; ResolveRect(c, t, x0, y0, w, h);
      auto srcIt = g_targets.find(srcKey);
      if (srcIt == g_targets.end()) return;
      Target& src = srcIt->second;
      int dw = std::max(1, int(t.width * s)), dh = std::max(1, int(t.height * s));
      // substitui pendência anterior do mesmo destino (a antiga nunca foi usada)
      for (size_t i = 0; i < g_pendingCopies.size(); ++i)
        if (g_pendingCopies[i].dst == key) { g_pendingCopies.erase(g_pendingCopies.begin() + i); ++g_copiesSkipped; break; }
      bool full = x0 == 0 && y0 == 0 && w == int(t.width) && h == int(t.height) && dw == src.w && dh == src.h;
      if (full && !src.holder && !keep) {
        // Tela cheia: o destino fica com a própria textura do alvo (sem cópia); o alvo segue com a textura antiga
        // do destino (ping-pong) e o próximo desenho nele limpa/sobrescreve como antes.
        FlushCopiesFrom(srcKey);
        Target& dst = g_resolved[key];
        // destino com FBO completo (cor+profundidade) para a troca ser de FBO inteiro: zero chamadas GL
        if (dst.w != dw || dst.h != dh || !dst.texture || !dst.depth) CreateTarget(dst, dw, dh, true);
        dst.sharedFrom = 0;
        if (std::getenv("NIER_TRACE_RESOLVE")) std::fprintf(stderr, "[nier-swap] alvo %016llX tex %u -> destino %016llX (tex antiga %u)\n", (unsigned long long)srcKey, src.texture, (unsigned long long)key, dst.texture);
        std::swap(src.texture, dst.texture);
        std::swap(src.fbo, dst.fbo);
        std::swap(src.depth, dst.depth);
        dst.from3D = src.drew3DFrame == g_frames.load() || src.gameClearFrame == g_frames.load();
        src.holder = key; src.holderColorOnly = false;
        static bool noClear = std::getenv("NIER_NO_CLEAR_ALIAS") != nullptr;  // A/B: comportamento antigo (conteúdo antigo do ping-pong)
        if (!noClear) src.clearedFrame = ~0ull;  // o próximo desenho no alvo limpa: entrar sem limpar recarrega os tiles
        DiscardDepth(dst.fbo, dst.depth);
        ++g_aliases;
      } else if (full && !src.holder && keep == 2) {
        // O alvo continua em uso, mas o próximo desenho nele regrava a tela inteira (pós-processo em pingue-pongue):
        // troca só a textura de cor (a profundidade da cena fica no alvo para os desenhos seguintes), sem cópia.
        FlushCopiesFrom(srcKey);
        Target& dst = g_resolved[key];
        if (dst.w != dw || dst.h != dh || !dst.texture) CreateTarget(dst, dw, dh, false);
        dst.sharedFrom = 0;
        std::swap(src.texture, dst.texture);
        BindFbo(dst.fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst.texture, 0);
        BindFbo(src.fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src.texture, 0);
        if (g_discardColor) { static const GLenum att[] = {GL_COLOR_ATTACHMENT0}; g_discardColor(GL_FRAMEBUFFER, 1, att); }
        dst.from3D = src.drew3DFrame == g_frames.load() || src.gameClearFrame == g_frames.load();
        src.holder = key; src.holderColorOnly = true;
        ++g_aliases;
      } else if (src.holder && src.holder != key) {
        // conteúdo está numa textura resolvida (alias/passe direto anterior)
        Target& holder = g_resolved[src.holder];
        Target& dst = g_resolved[key];
        if (full && holder.w == dw && holder.h == dh && holder.texture) {
          // mesma tela inteira para um segundo destino: aponta para o outro destino neste quadro (sem cópia)
          dst.sharedFrom = src.holder; dst.sharedFrame = g_frames.load(); dst.from3D = holder.from3D;
          ++g_aliases;
        } else {
          dst.sharedFrom = 0;
          if (dst.w != dw || dst.h != dh) CreateTarget(dst, dw, dh, false);
          if (g_frameSampled.count(key) || g_everSampled.count(key)) DoCopy(PendingCopy{src.holder, key, int(x0 * s), int(y0 * s), dw, dh, true});
          else ++g_copiesSkipped;
        }
      } else if (!src.holder) {
        Target& dst = g_resolved[key];
        dst.sharedFrom = 0;
        if (full && src.lastCopy && src.lastCopy != key && g_resolved.count(src.lastCopy) && g_resolved[src.lastCopy].texture) {
          // mesma cena já copiada para outro destino neste passe: referencia, sem 2ª cópia
          dst.sharedFrom = src.lastCopy; dst.sharedFrame = g_frames.load(); dst.from3D = g_resolved[src.lastCopy].from3D;
          if (dst.w != dw || dst.h != dh) CreateTarget(dst, dw, dh, false);
          ++g_aliases;
        } else {
          if (dst.w != dw || dst.h != dh) CreateTarget(dst, dw, dh, false);
          // Retângulo parcial ou passe que continua: copia só se o destino for amostrado (neste quadro ou alguma vez).
          if (g_frameSampled.count(key) || g_everSampled.count(key)) {
            g_pendingCopies.push_back({srcKey, key, int(x0 * s), int(y0 * s), dw, dh, false});
            FlushCopiesFrom(srcKey);  // cópia já (semântica do Resolve), só para destinos usados
            if (full) src.lastCopy = key;
          } else {
            ++g_copiesSkipped;      // ninguém amostra este destino: a cópia é pulada
          }
        }
      }
    }
  }
  if (!(c.flags & 4) && c.fetch != SIZE_MAX) { auto t = xenos::DecodeFetch(f.blob.data() + c.fetch); ReadbackSmallResolve(c, srcKey, t, c.level); }
  // Resolve com limpeza (D3DRESOLVE_CLEARRENDERTARGET 0x100 / CLEARDEPTHSTENCIL 0x200, a confirmar).
  if (clears) {
    Target& src = g_targets[srcKey];
    static const bool abNoFresh = std::getenv("NIER_AB_NO_CLEARFRESH") != nullptr;
    if ((c.flags & 0x100) && c.fetch == SIZE_MAX && !abNoFresh) src.gameClearFrame = g_frames.load();  // ClearF do jogo: a tela resolvida depois vale para a interface
    if (std::getenv("NIER_TRACE_RESOLVE")) std::fprintf(stderr, "[nier-clear-replay] alvo %016llX fbo %u tex %u holder %016llX flags %X argb %08X\n", (unsigned long long)srcKey, src.fbo, src.texture, (unsigned long long)src.holder, c.flags, c.argb);
    TargetClear clear{c.flags, c.argb, c.clearDepth, c.hasRect && c.fetch == SIZE_MAX, {}};
    if (clear.hasRect) std::copy_n(c.rect, 4, clear.rect.begin());
    src.pendingClears.push_back(clear);
    // Limpeza de cor do alvo inteiro: o conteúdo mais novo volta a ser o do próprio alvo. Sem isso, depois de uma troca
    // de textura no Resolve (holder), o Resolve seguinte copiava a tela antiga em vez da limpa (logos sem o fundo branco).
    const bool partial = clear.hasRect && src.w && (c.rect[0] > 0 || c.rect[1] > 0 || c.rect[2] * s < src.w - 1 || c.rect[3] * s < src.h - 1);
    if ((c.flags & 0x100) && !partial) { src.holder = 0; src.holderColorOnly = false; src.lastCopy = 0; }
  }
}

// Opt-in frozen-command image audit. Two reference replays must first agree;
// otherwise temporal framebuffer/texture dependencies make this test inconclusive.
void AuditBufferImage(const Frame& work) {
  static const char* output = std::getenv("NIER_BUFFER_AUDIT");
  if (!output || ReferenceBuffers()) return;
  static auto start = Clock::now(); static bool done = false;
  if (done || Ms(start, Clock::now()) < 70000) return;
  size_t sceneDraws = 0;
  for (const auto& c : work.cmds) if (c.kind == Kind::Draw && !c.up) ++sceneDraws;
  if (sceneDraws < 50) return;
  auto originalTarget = g_targets.find(g_mainTarget);
  if (originalTarget == g_targets.end()) return;
  auto logicalTarget = [&](const Target& stored) -> const Target& {
    if (stored.holder) {
      auto it = g_resolved.find(stored.holder);
      if (it != g_resolved.end() && it->second.texture) return it->second;
    }
    return stored;
  };
  const auto& target = logicalTarget(originalTarget->second);
  std::vector<uint8_t> originalMain(size_t(target.w) * target.h * 4), finalMain;
  glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
  glReadPixels(0, 0, target.w, target.h, GL_RGBA, GL_UNSIGNED_BYTE, originalMain.data()); // LEVE_OK: diagnostic NIER_BUFFER_AUDIT only
  size_t litPixels = 0;
  for (size_t i = 0; i < originalMain.size(); i += 4)
    litPixels += std::max({originalMain[i], originalMain[i + 1], originalMain[i + 2]}) > 24;
  if (litPixels * 20 < originalMain.size() / 4) return; // wait past black fades/credits
  done = true;
  auto replay = [&](bool reference, const char* label) {
    g_bufferAuditReference = reference; g_mainTarget = 0;
    g_pendingCopies.clear();
    for (auto& [key, target] : g_targets) target.clearedFrame = ~0ull;
    for (size_t i = 0; i < work.cmds.size(); ++i) {  // mesmo plano de Resolve do quadro (g_redirects/g_resolveDirect)
      const Cmd& c = work.cmds[i];
      bool planned = i < g_redirects.size();
      if (c.kind == Kind::Draw) ReplayDraw(work, c, planned ? g_redirects[i] : Redirect{});
      else if (c.kind == Kind::Resolve) ReplayResolve(work, c, planned && g_resolveDirect[i] != 0, planned ? int(g_resolveKeep[i]) : 0);
    }
    g_bufferAuditReference = false;
    std::vector<uint8_t> pixels;
    auto readTargets = [&](const auto& targets, const char* kind) {
      for (const auto& [key, stored] : targets) {
        const auto& target = logicalTarget(stored);
        if (!target.fbo || target.w < 1 || target.h < 1) continue;
        std::vector<uint8_t> rgba(size_t(target.w) * target.h * 4);
        glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
        glReadPixels(0, 0, target.w, target.h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data()); // LEVE_OK: diagnostic NIER_BUFFER_AUDIT only
        if (kind[0] == 'c' && key == g_mainTarget) finalMain = rgba;
        const uint64_t header[] = {key, uint64_t(target.w), uint64_t(target.h)};
        const auto* raw = reinterpret_cast<const uint8_t*>(header);
        pixels.insert(pixels.end(), raw, raw + sizeof header);
        pixels.insert(pixels.end(), rgba.begin(), rgba.end());
        if (label) {
          char suffix[128]; std::snprintf(suffix, sizeof suffix, "/buffer-%s-%s-%016llx.ppm", label, kind, (unsigned long long)key);
          std::string name = std::string(output) + suffix;
          if (FILE* file = std::fopen(name.c_str(), "wb")) {
            std::fprintf(file, "P6\n%d %d\n255\n", target.w, target.h);
            for (int y = target.h - 1; y >= 0; --y) for (int x = 0; x < target.w; ++x)
              std::fwrite(rgba.data() + (size_t(y) * target.w + x) * 4, 1, 3, file);
            std::fclose(file);
          }
        }
      }
    };
    readTargets(g_targets, "color"); readTargets(g_resolved, "resolve");
    return pixels;
  };
  auto ref0 = replay(true, nullptr), ref1 = replay(true, "reference"), candidate = replay(false, "candidate"), ref2 = replay(true, nullptr);
  size_t differences = 0;
  if (ref1.size() == candidate.size())
    for (size_t i = 0; i < ref1.size(); ++i) differences += ref1[i] != candidate[i];
  bool stable = !ref1.empty() && ref0 == ref1 && ref1 == ref2 && originalMain == finalMain;
  bool equal = stable && ref1 == candidate;
  std::fprintf(stderr, "[nier-buffer-audit] %s frame %llu scene_draws %zu targets %zu bytes %zu differences %zu stable_reference %d original_lit_pixels %zu stable_replays %d original_match %d GL 0x%x\n",
               equal ? "PASS" : stable ? "FAIL" : "INCONCLUSIVE", (unsigned long long)g_frames.load(), sceneDraws,
               g_targets.size() + g_resolved.size(), ref1.size(), differences, int(stable), litPixels, int(ref0 == ref1 && ref1 == ref2), int(originalMain == finalMain), glGetError()); // LEVE_OK: diagnostic NIER_BUFFER_AUDIT only

}

void PresentToWindow() {
  auto it = g_targets.find(g_mainTarget);
#ifdef NIER_RENDER_VULKAN
  if (it != g_targets.end()) {  // Aquário: alvo principal direto na tela (sem passe de apresentação)
    GLuint shown = it->second.texture;
    if (it->second.holder) if (auto h = g_resolved.find(it->second.holder); h != g_resolved.end() && h->second.texture) shown = h->second.texture;
    if (nxgl::PresentDirect(shown)) { eglSwapBuffers(g_eglDisplay, g_eglSurface); return; }
  }
#endif
  int ww = 1280, wh = 720;
#ifdef NIER_RENDER_VULKAN
  nxgl::PresentSize(ww, wh);
#endif
  if (!UsingPbuffer()) SDL_GetWindowSizeInPixels(g_window, &ww, &wh);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, ww, wh);
  glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
  glColorMask(1, 1, 1, 1);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  if (it != g_targets.end()) {
    int pw = std::min(ww, wh * 16 / 9), ph = pw * 9 / 16;  // letterbox 16:9, sem esticar
    glViewport((ww - pw) / 2, (wh - ph) / 2, pw, ph);
    glUseProgram(g_blitProgram);
    glActiveTexture(GL_TEXTURE0);
    GLuint shown = it->second.texture;
    if (it->second.holder) if (auto h = g_resolved.find(it->second.holder); h != g_resolved.end() && h->second.texture) shown = h->second.texture;
    glBindTexture(GL_TEXTURE_2D, shown);
    glUniform4f(g_blitRect, 1, 1, 0, 0);
    glUniform1f(g_blitFlip, 1.0f);
    glBindBuffer(GL_ARRAY_BUFFER, g_blitBuffer);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    for (uint32_t i = 1; i < kMaxInputs; ++i) glDisableVertexAttribArray(i);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  // NIER_GLES2_CAPTURE=<arquivo.ppm>: grava o quadro apresentado (a cada 3 s) para prova automatizada.
  if (const char* capture = std::getenv("NIER_GLES2_CAPTURE")) {
    // NIER_GLES2_CAPTURE_EVERY=<s> (padrão 3), contado a partir do 1º quadro apresentado.
    static const int every = std::getenv("NIER_GLES2_CAPTURE_EVERY") ? std::max(1, std::atoi(std::getenv("NIER_GLES2_CAPTURE_EVERY"))) : 3;
    static Clock::time_point lastShot = every > 3 ? Clock::now() : Clock::time_point{};
    if (Clock::now() - lastShot > std::chrono::seconds(every) && ww > 0 && wh > 0) {
      lastShot = Clock::now();
      std::vector<uint8_t> px(size_t(ww) * wh * 4);
      glPixelStorei(GL_PACK_ALIGNMENT, 1);
      glReadPixels(0, 0, ww, wh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());  // LEVE_OK: captura de prova opt-in (NIER_GLES2_CAPTURE), nunca em entrega
      static unsigned shot = 0;
      std::string target = capture;
      if (target.size() < 4 || target.compare(target.size() - 4, 4, ".ppm") != 0) {  // diretório: numeradas
        char name[48]; std::snprintf(name, sizeof name, "/quadro_%03u_%06llu.ppm", shot++, (unsigned long long)g_frames.load());
        target += name;
      }
      std::string tmp = target + ".tmp";
      if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
        std::fprintf(f, "P6\n%d %d\n255\n", ww, wh);
        for (int y = wh - 1; y >= 0; --y) for (int x = 0; x < ww; ++x) std::fwrite(&px[(size_t(y) * ww + x) * 4], 1, 3, f);
        std::fclose(f);
        std::rename(tmp.c_str(), target.c_str());
      }
    }
  }
  if (UsingPbuffer()) eglSwapBuffers(g_eglDisplay, g_eglSurface);
  else SDL_GL_SwapWindow(g_window);
}


// ---------------------------------------------------------------- C1-K1 banco de replay (gravação/leitura)
// NIER_FRAME_DUMP=<dir>: grava UM quadro (o primeiro com >= NIER_FRAME_DUMP_DRAWS desenhos 3D depois de
// NIER_FRAME_DUMP_AT segundos do 1º quadro; padrões 50 e 0) em <dir>/frame.bin: comandos, estado, shaders
// traduzidos, buffers, jobs de skinning prontos e as páginas da memória física que o replay leu. O cache de
// texturas é esvaziado antes desse quadro para que toda textura seja lida (e registrada). nier_replay_bench reproduz.
struct DumpWriter {
  FILE* f = nullptr;
  void raw(const void* p, size_t n) { std::fwrite(p, 1, n, f); }
  template<class T> void pod(const T& v) { raw(&v, sizeof v); }
  void str(const std::string& v) { uint64_t n = v.size(); pod(n); raw(v.data(), n); }
  template<class T> void vec(const std::vector<T>& v) { uint64_t n = v.size(); pod(n); if (n) raw(v.data(), n * sizeof(T)); }
};
struct DumpReader {
  const uint8_t* p = nullptr; const uint8_t* end = nullptr; bool ok = true;
  void raw(void* d, size_t n) { if (size_t(end - p) < n) { ok = false; std::memset(d, 0, n); return; } std::memcpy(d, p, n); p += n; }
  template<class T> T pod() { T v{}; raw(&v, sizeof v); return v; }
  std::string str() { uint64_t n = pod<uint64_t>(); if (n > size_t(end - p)) { ok = false; return {}; } std::string v(reinterpret_cast<const char*>(p), n); p += n; return v; }
  template<class T> std::vector<T> vec() { uint64_t n = pod<uint64_t>(); std::vector<T> v; if (n * sizeof(T) > size_t(end - p)) { ok = false; return v; } v.resize(n); if (n) raw(v.data(), n * sizeof(T)); return v; }
};
constexpr uint32_t kDumpMagic = 0x4E524433, kDumpMagicV2 = 0x4E524432, kDumpMagicV1 = 0x4E524431;  // NRD3 adds the original depth clear value.
std::set<uint32_t> g_dumpPages;
bool g_dumpDone = false;
bool FrameDumpWanted(const Frame& work) {
  static const char* dir = std::getenv("NIER_FRAME_DUMP");
  if (!dir || g_dumpDone) return false;
  static Clock::time_point start = Clock::now();
  static double at = std::getenv("NIER_FRAME_DUMP_AT") ? std::atof(std::getenv("NIER_FRAME_DUMP_AT")) : 0.0;
  static size_t minDraws = std::getenv("NIER_FRAME_DUMP_DRAWS") ? size_t(std::atoi(std::getenv("NIER_FRAME_DUMP_DRAWS"))) : 50;
  // NIER_FRAME_DUMP_SLOW=ms: depois de AT, grava o 1º quadro com média dos últimos 10 intervalos >= ms (cena pesada)
  static const double slow = std::getenv("NIER_FRAME_DUMP_SLOW") ? std::atof(std::getenv("NIER_FRAME_DUMP_SLOW")) : 0.0;
  static Clock::time_point last = Clock::now(); static double avg = 0;
  const Clock::time_point now = Clock::now();
  avg = avg * 0.9 + std::chrono::duration<double, std::milli>(now - last).count() * 0.1; last = now;
  if (std::chrono::duration<double>(now - start).count() < at) return false;
  if (slow > 0 && avg < slow) return false;
  size_t d = 0; for (const auto& c : work.cmds) if (c.kind == Kind::Draw && !c.up) ++d;
  return d >= minDraws;
}
void BeginDump() {
  g_dumpPages.clear(); t_recPages = &g_dumpPages;
}
void EndDump(const Frame& work) {
  t_recPages = nullptr; g_dumpDone = true;
  std::string path = std::string(std::getenv("NIER_FRAME_DUMP")) + "/frame.bin";
  const std::string temporary = path + ".part";
  DumpWriter w; w.f = std::fopen(temporary.c_str(), "wb");
  if (!w.f) { std::fprintf(stderr, "[nier-dump] não abriu %s\n", path.c_str()); return; }
  std::setvbuf(w.f, nullptr, _IOFBF, 256 * 1024);
  w.pod(kDumpMagic); w.pod(g_config.renderWidth); w.pod(g_config.renderHeight);
  // shaders
  std::map<uint64_t, const GuestShader*> shaders;
  std::map<uint64_t, buffers::Ref> payloads;
  for (const auto& c : work.cmds) {
    if (c.vs) shaders[c.vs->key ^ 1] = c.vs;
    if (c.ps) shaders[c.ps->key ^ 2] = c.ps;
    for (uint32_t i = 0; i < kMaxInputs; ++i) if (c.vertexData[i]) payloads[c.vertexData[i]->serial] = c.vertexData[i];
    if (c.indexData) payloads[c.indexData->serial] = c.indexData;
  }
  w.pod(uint64_t(shaders.size()));
  for (auto& [k, sh] : shaders) {
    w.pod(k); w.pod(sh->ok); w.pod(sh->pixel); w.pod(sh->key); w.str(sh->source); w.str(sh->error);
    w.vec(sh->inputs); w.vec(sh->literals); w.pod(sh->textureMask); w.raw(sh->booleanMask, sizeof sh->booleanMask);
    w.pod(sh->inputMask); w.pod(sh->outputMask); w.pod(sh->relativeConstants); w.vec(sh->constMap);
  }
  w.pod(uint64_t(payloads.size()));
  for (auto& [serial, d] : payloads) {
    w.pod(serial); w.pod(d->sample); w.pod(d->input); w.pod(d->endian); w.pod(d->count); w.pod(d->layout); w.vec(d->raw); w.vec(d->bytes);
  }
  w.vec(std::vector<uint8_t>(work.blob.begin(), work.blob.end())); w.pod(work.presentInterval);
  w.pod(uint64_t(work.cmds.size()));
  for (const auto& c : work.cmds) {
    w.pod(c.kind); w.pod(uint64_t(c.vs ? c.vs->key ^ 1 : 0)); w.pod(uint64_t(c.ps ? c.ps->key ^ 2 : 0)); w.str(c.skipReason ? c.skipReason : "");
    w.pod(c.state); w.pod(c.indices); w.pod(c.fetch); w.raw(c.inputs, sizeof c.inputs);
    for (uint32_t i = 0; i < kMaxInputs; ++i) w.pod(uint64_t(c.vertexData[i] ? c.vertexData[i]->serial : 0));
    w.pod(uint64_t(c.indexData ? c.indexData->serial : 0));
    w.pod(c.indexAddress); w.raw(c.streamInputs, sizeof c.streamInputs); w.pod(c.streamIndices); w.pod(c.residentInputs); w.pod(c.residentIndices);
    w.pod(c.inputCount); w.pod(c.vertexCount); w.pod(c.indexCount); w.pod(c.flags); w.pod(c.argb); w.pod(c.clearDepth); w.raw(c.rect, sizeof c.rect); w.pod(c.hasRect);
    w.pod(c.up); w.pod(c.prim); w.pod(c.mode); w.pod(c.skinJob); w.pod(c.level);
  }
  w.pod(uint64_t(work.skinJobs.size()));
  for (const auto& j : work.skinJobs) {
    WaitSkinJob(*j);
    w.pod(j->ok); w.pod(uint64_t(j->nOuts)); w.pod(j->vertices); w.pod(j->ms);
    for (size_t k = 0; k < j->nOuts; ++k) { w.pod(j->outs[k].first); w.vec(j->outs[k].second); w.pod(uint8_t(k < j->points.size() && j->points[k])); }
  }
  w.pod(uint64_t(g_dumpPages.size()));
  for (uint32_t pg : g_dumpPages) { w.pod(pg); w.raw(g_mem.physicalBase + (size_t(pg) << 12), 4096); }
  long bytes = std::ftell(w.f);
  const bool written = !std::ferror(w.f);
  const bool closed = std::fclose(w.f) == 0;
  if (!written || !closed || std::rename(temporary.c_str(), path.c_str()) != 0) {
    std::fprintf(stderr, "[nier-dump] gravação incompleta: %s\n", temporary.c_str());
    return;
  }
  std::fprintf(stderr, "[nier-dump] quadro gravado em %s: %zu comandos, %zu shaders, %zu buffers, %zu jobs de skinning, %zu páginas (%.1f MB)\n",
               path.c_str(), work.cmds.size(), shaders.size(), payloads.size(), work.skinJobs.size(), g_dumpPages.size(), bytes / 1048576.0);
}
// Leitura (nier_replay_bench). Memória física: g_mem.physicalBase já reservado pelo chamador.
bool LoadFrameDump(const char* path, Frame& frame) {
  FILE* f = std::fopen(path, "rb"); if (!f) return false;
  std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
  static std::vector<uint8_t> data; data.resize(size_t(n)); if (std::fread(data.data(), 1, data.size(), f) != data.size()) { std::fclose(f); return false; } std::fclose(f);
  DumpReader r; r.p = data.data(); r.end = data.data() + data.size();
  uint32_t magic = r.pod<uint32_t>();
  if (magic != kDumpMagic && magic != kDumpMagicV2 && magic != kDumpMagicV1) return false;
  const bool v2 = magic != kDumpMagicV1;
  g_config.renderWidth = r.pod<int>(); g_config.renderHeight = r.pod<int>();
  std::map<uint64_t, const GuestShader*> shaders;
  for (uint64_t k = 0, ns = r.pod<uint64_t>(); k < ns && r.ok; ++k) {
    auto* sh = new GuestShader;
    uint64_t key = r.pod<uint64_t>(); sh->ok = r.pod<bool>(); sh->pixel = r.pod<bool>(); sh->key = r.pod<uint64_t>(); sh->source = r.str(); sh->error = r.str();
    sh->inputs = r.vec<VertexInput>(); sh->literals = r.vec<float>(); sh->textureMask = r.pod<uint32_t>(); r.raw(sh->booleanMask, sizeof sh->booleanMask);
    sh->inputMask = r.pod<uint8_t>(); sh->outputMask = r.pod<uint8_t>(); sh->relativeConstants = r.pod<bool>(); sh->constMap = r.vec<uint16_t>();
    shaders[key] = sh;
  }
  std::map<uint64_t, buffers::Ref> payloads;
  for (uint64_t k = 0, np = r.pod<uint64_t>(); k < np && r.ok; ++k) {
    auto d = std::make_shared<buffers::Payload>();
    d->serial = r.pod<uint64_t>(); d->sample = r.pod<uint64_t>(); d->input = r.pod<VertexInput>(); d->endian = r.pod<uint32_t>(); d->count = r.pod<uint32_t>();
    d->layout = r.pod<buffers::Layout>(); d->raw = r.vec<uint8_t>(); d->bytes = r.vec<uint8_t>(); d->cacheable.store(true);
    payloads[d->serial] = d;
  }
  { auto v = r.vec<uint8_t>(); frame.blob.assign(v.begin(), v.end()); } frame.presentInterval = r.pod<uint32_t>();
  static std::vector<std::string> reasons;
  for (uint64_t k = 0, nc = r.pod<uint64_t>(); k < nc && r.ok; ++k) {
    Cmd c{r.pod<Kind>()};
    uint64_t vk = r.pod<uint64_t>(), pk = r.pod<uint64_t>(); std::string why = r.str();
    c.vs = vk ? shaders[vk] : nullptr; c.ps = pk ? shaders[pk] : nullptr;
    if (!why.empty()) { reasons.push_back(why); c.skipReason = strdup(why.c_str()); }
    c.state = r.pod<size_t>(); c.indices = r.pod<size_t>(); c.fetch = r.pod<size_t>(); r.raw(c.inputs, sizeof c.inputs);
    for (uint32_t i = 0; i < kMaxInputs; ++i) { uint64_t sr = r.pod<uint64_t>(); if (sr) c.vertexData[i] = payloads[sr]; }
    { uint64_t sr = r.pod<uint64_t>(); if (sr) c.indexData = payloads[sr]; }
    c.indexAddress = r.pod<uint64_t>(); r.raw(c.streamInputs, sizeof c.streamInputs); c.streamIndices = r.pod<size_t>(); c.residentInputs = r.pod<uint32_t>(); c.residentIndices = r.pod<bool>();
    c.inputCount = r.pod<uint32_t>(); c.vertexCount = r.pod<uint32_t>(); c.indexCount = r.pod<uint32_t>(); c.flags = r.pod<uint32_t>(); c.argb = r.pod<uint32_t>();
    if (magic == kDumpMagic) c.clearDepth = r.pod<float>();
    r.raw(c.rect, sizeof c.rect); c.hasRect = r.pod<bool>();
    c.up = r.pod<bool>(); c.prim = r.pod<uint8_t>(); c.mode = r.pod<GLenum>(); c.skinJob = r.pod<int>(); c.level = r.pod<uint8_t>();
    frame.cmds.push_back(c);
  }
  for (uint64_t k = 0, nj = r.pod<uint64_t>(); k < nj && r.ok; ++k) {
    auto j = std::make_shared<SkinJob>();
    j->ok = r.pod<bool>(); uint64_t no = r.pod<uint64_t>(); j->vertices = r.pod<uint32_t>(); j->ms = r.pod<double>();
    for (uint64_t o = 0; o < no; ++o) { int in = r.pod<int>(); auto v = r.vec<float>(); j->outs.push_back({in, std::move(v)}); j->points.push_back(v2 ? r.pod<uint8_t>() != 0 : true); }
    j->nOuts = j->outs.size(); j->done.store(true);
    if (j->ok) PackSkinDirections(*j, j->points);
    frame.skinJobs.push_back(j);
  }
  uint64_t np = r.pod<uint64_t>();
  g_replayPages.assign(0x20000000u >> 12, false);
  for (uint64_t k = 0; k < np && r.ok; ++k) {
    const uint32_t pg = r.pod<uint32_t>();
    if (pg >= g_replayPages.size()) return false;
    g_replayPages[pg] = true;
    r.raw(g_mem.physicalBase + (size_t(pg) << 12), 4096);
  }
  std::fprintf(stderr, "[nier-bench] dump %s: %zu comandos, %zu shaders, %zu buffers, %zu jobs, %llu páginas, interno %dx%d%s\n", path, frame.cmds.size(), shaders.size(), payloads.size(), frame.skinJobs.size(), (unsigned long long)np, g_config.renderWidth, g_config.renderHeight, r.ok ? "" : " (TRUNCADO)");
  return r.ok;
}
// O atlas de efeitos também contém faíscas e golpes. A névoa baixa da vila usa
// seis células contíguas na segunda linha e uma tinta verde-acinzentada.
bool IsVillageGroundMist(const Frame& frame, const Cmd& c) {
  if (!c.vs || c.vs->key != 0x9361005ec29c601cull || !c.ps || c.ps->key != 0x71a4ad8eff6de127ull ||
      c.prim != 13 || c.inputCount != 6 || !c.vertexCount) return false;
  const auto atlas = xenos::DecodeFetch(Field(frame.blob.data() + c.state, kFetchConstants));
  if (atlas.width != 2048 || atlas.height != 2048 || atlas.format != xenos::kDXT5) return false;
  float color[4];
  if (c.vertexData[2]) {
    if (!FirstVertex(c.vertexData[2], color)) return false;
  } else if (c.inputs[2]) {
    std::memcpy(color, frame.blob.data() + c.inputs[2], sizeof(color));
  } else return false;
  if (std::fabs((color[1] - color[0]) - 2.0f / 255.0f) > 0.0001f) return false;
  auto decoded = FloatsFor(c.vertexData[1], c.vertexCount);
  const float* uv = decoded ? decoded->data() : nullptr;
  if (!uv && c.inputs[1]) uv = reinterpret_cast<const float*>(frame.blob.data() + c.inputs[1]);
  if (!uv) return false;
  for (uint32_t n = 0; n < c.vertexCount; ++n, uv += 4) {
    if (!(uv[0] >= 7.0f / 16 && uv[0] < 13.0f / 16 && uv[1] >= 1.0f / 16 && uv[1] < 2.0f / 16)) return false;
  }
  return true;
}
uint32_t ReplayFrameCore(Frame& work) {
  g_palFrame = &work;
  g_programMs = 0;
  g_mainTarget = 0;
  for (auto& [k, t] : g_targets) t.pendingClears.clear();  // limpeza pendente não atravessa o quadro
  g_runIdx = 0;
  { static uint32_t n = 0; g_covFrame = (n++ & 7) == 0; }
  uint32_t frameDraws = 0;
  g_frameSampled.clear();
  for (Cmd& c : work.cmds) {
    if (c.kind != Kind::Draw || !c.ps) continue;
    c.omitGroundMist = NoFog() && IsVillageGroundMist(work, c);
    if (c.omitGroundMist) continue;
    const uint8_t* st = work.blob.data() + c.state;
    for (uint32_t mask = c.ps->textureMask; mask; mask &= mask - 1) {
      const unsigned slot = std::countr_zero(mask);
      const auto tf = xenos::DecodeFetch(Field(st, kFetchConstants + 24 * slot));
      g_frameSampled.insert(TexKey(tf));
    }
  }
  OcclusionBegin();
  PrepareFrameStreams(work);
  PlanDirectPasses(work);
  // Sombra dinâmica em quadros alternados (NIER_SHADOW_RATE, padrão 2 no Vulkan): no quadro de descanso o mapa e a
  // máscara (alvo direto de tela) ficam como estavam; a composição usa a máscara do quadro anterior.
  {
#ifdef NIER_RENDER_VULKAN
    static const int rate = std::getenv("NIER_SHADOW_RATE") ? std::atoi(std::getenv("NIER_SHADOW_RATE")) : 2;
#else
    static const int rate = std::getenv("NIER_SHADOW_RATE") ? std::atoi(std::getenv("NIER_SHADOW_RATE")) : 1;
#endif
    g_shadowMasks.clear();
    bool loose = false;
    if (rate > 1 && !g_skipShadow)
      for (size_t k = 0; k < work.cmds.size(); ++k)
        if (work.cmds[k].kind == Kind::Draw && g_drawClass[k] == 4) { if (g_redirects[k].key) g_shadowMasks.insert(g_redirects[k].key); else loose = true; }
    static std::set<uint64_t> lastMasks; static int held = 0;
    g_shadowHold = rate > 1 && !loose && !g_shadowMasks.empty() && g_shadowMasks == lastMasks && held < rate - 1 && g_shadowDrawn + 1 + uint64_t(held) == g_frames.load();
    if (g_shadowHold) ++held; else { held = 0; lastMasks = g_shadowMasks; if (!g_shadowMasks.empty()) g_shadowDrawn = g_frames.load(); }
  }
  for (size_t oi = 0; oi < g_order.size(); ++oi) {
    size_t i = g_order[oi];
    const Cmd& c = work.cmds[i];
    if (oi + 2 < g_order.size()) {  // A35 em ordem: pede antes o comando seguinte e o miolo do estado dele
      const Cmd& n = work.cmds[g_order[oi + 2]];
      __builtin_prefetch(&n); __builtin_prefetch(reinterpret_cast<const char*>(&n) + 64);
      const Cmd& m = work.cmds[g_order[oi + 1]];
      if (m.kind == Kind::Draw) {
        const uint8_t* st = work.blob.data() + m.state;
        __builtin_prefetch(Field(st, kSurfaceInfo)); __builtin_prefetch(Field(st, kViewport)); __builtin_prefetch(Field(st, kBlendControl));
        for (int k = 0; k < 6; ++k) { __builtin_prefetch(Field(st, kVertexConstants + 64 * k)); __builtin_prefetch(Field(st, kPixelConstants + 64 * k)); __builtin_prefetch(Field(st, kFetchConstants + 64 * k)); }
      }
    }
    if (c.omitGroundMist) continue;
    if (c.kind == Kind::Resolve && g_abMode == 3) continue;
    if (c.kind == Kind::Resolve) OcclusionFlush();
    if (g_runOpen && c.kind != Kind::Draw) RunClose(work);
    if (c.kind == Kind::Resolve && std::getenv("NIER_TRACE_RESOLVE")) { static int n = 0; if (n++ < 40) { auto tf = c.fetch != SIZE_MAX ? xenos::DecodeFetch(work.blob.data() + c.fetch) : xenos::TextureFetch{}; const uint8_t* st = work.blob.data() + c.state; std::fprintf(stderr, "[nier-resolve-trace] cmd %zu flags %08X argb %08X destino base %08X %ux%u fmt %u | origem surf %08X color %08X | direto %d mantém %d\n", i, c.flags, c.argb, tf.base, tf.width, tf.height, unsigned(tf.format), BE32(Field(st, kSurfaceInfo)), BE32(Field(st, kColorInfo)), int(g_resolveDirect[i]), int(g_resolveKeep[i])); } }
    static const bool abSkipClearF = std::getenv("NIER_AB_SKIP_CLEARF") != nullptr;  // A/B: ignora as limpezas do jogo na reprodução
    if (abSkipClearF && c.kind == Kind::Resolve && c.fetch == SIZE_MAX && (c.flags & 0x300)) continue;
    static const int abSkipIdx = std::getenv("NIER_AB_SKIP_CMD") ? std::atoi(std::getenv("NIER_AB_SKIP_CMD")) : -1;
    if (int(i) == abSkipIdx) continue;
    if (c.kind == Kind::Resolve) { auto tr0 = Clock::now(); ReplayResolve(work, c, g_resolveDirect[i] != 0, int(g_resolveKeep[i])); ++g_resolves; g_pResolve += Ms(tr0, Clock::now()); }
    else if (c.kind == Kind::Skip) Skip(c.skipReason);
    else {
      uint8_t cls = g_drawClass[i];
      if (cls == 2 && g_skipPrepass) { ++g_skippedPrepass; continue; }
      if (g_shadowHold && (cls == 1 || cls == 4 || g_shadowMasks.count(g_redirects[i].key))) { ++g_skippedShadow; continue; }
      if (cls == 1 || cls == 4) ++g_shadowDraws;
      if (cls == 1 && g_skipShadow) { ++g_skippedShadow; continue; }
      if (cls == 4 && g_skipShadow) {
        // recepção de sombra sem mapa de sombra: o destino (máscara) fica branco = tudo iluminado
        ++g_skippedReceive;
        const Redirect& rd = g_redirects[i];
        if (rd.key) { Target& t = DirectTarget(rd.key, rd.w, rd.h); if (t.whiteFrame != g_frames.load()) { t.whiteFrame = g_frames.load(); glColorMask(1, 1, 1, 1); glClearColor(1, 1, 1, 1); glClear(GL_COLOR_BUFFER_BIT); g_gl.fixedValid = false; } }
        continue;
      }
      if ((g_abMode == 1 && cls == 3) || (g_abMode == 2 && cls == 0)) continue;
      static uint32_t abHalf = 0;
      if (g_abMode == 11 && cls == 0 && !c.up && (++abHalf & 1)) continue;  // AB: metade dos desenhos de cenário
      if (cls == 0 && !c.up && CullDraw(work, c)) { ++g_culledDraws; g_culledIndices += c.indexCount; continue; }
      if (cls == 0 && !c.up && !g_redirects[i].key && Occluded(work, c)) { ++g_culledDraws; continue; }
      g_idxByClass[cls] += c.indexCount; ++g_drawsByClass[cls];
      g_drawClassCurrent = cls;
      static const int maxDraws = std::getenv("NIER_REPLAY_MAX_DRAWS") ? std::atoi(std::getenv("NIER_REPLAY_MAX_DRAWS")) : 0;  // banco: corta o quadro (bisseção GL x Vulkan)
      if (maxDraws && int(frameDraws) >= maxDraws) break;
      static const int traceDraw = std::getenv("NIER_REPLAY_TRACE_DRAW") ? std::atoi(std::getenv("NIER_REPLAY_TRACE_DRAW")) : 0;
      static const uint64_t tracePs = std::getenv("NIER_TRACE_PS") ? std::strtoull(std::getenv("NIER_TRACE_PS"), nullptr, 16) : 0;
      if (tracePs && (c.ps->key == tracePs || tracePs == 1)) {
        const uint8_t* stt = work.blob.data() + c.state;
        std::fprintf(stderr, "[nier-trace-ps] ps %016llX desenho %u classe %u up %d idx %u colorControl %08X blend %08X depth %08X redirect %016llX\n", (unsigned long long)c.ps->key, frameDraws + 1, cls, int(c.up), c.indexCount,
                     BE32(Field(stt, kColorControl)), BE32(Field(stt, kBlendControl)), BE32(Field(stt, kDepthControl)), (unsigned long long)g_redirects[i].key);
        for (size_t k = 0; k < c.ps->constMap.size() && k < 4; ++k) { const uint8_t* pc = Field(stt, kPixelConstants + 16 * c.ps->constMap[k]); std::fprintf(stderr, "[nier-trace-ps]   PC[%zu] = %.6g %.6g %.6g %.6g\n", k, BEF(pc), BEF(pc + 4), BEF(pc + 8), BEF(pc + 12)); }
      }
      if (traceDraw && int(frameDraws) + 1 == traceDraw) {
        const uint8_t* stt = work.blob.data() + c.state;
        if (c.up) for (uint32_t in = 0; in < c.inputCount && in < 4; ++in) if (c.inputs[in]) { const float* v = reinterpret_cast<const float*>(work.blob.data() + c.inputs[in]); std::fprintf(stderr, "[nier-trace]   entrada %u: %g %g %g %g | %g %g %g %g\n", in, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]); }
        { std::string vsrc = c.vs->source; size_t m = vsrc.find("void main"); std::fprintf(stderr, "[nier-trace] VS:\n%s\n", m != std::string::npos ? vsrc.substr(m, 1500).c_str() : ""); }
        std::fprintf(stderr, "[nier-trace] desenho %d: vs %016llX ps %016llX classe %u up %d idx %u vtx %u colorControl %08X blend %08X depth %08X redirect %016llX\n", traceDraw,
                     (unsigned long long)c.vs->key, (unsigned long long)c.ps->key, cls, int(c.up), c.indexCount, c.vertexCount, BE32(Field(stt, kColorControl)), BE32(Field(stt, kBlendControl)), BE32(Field(stt, kDepthControl)), (unsigned long long)g_redirects[i].key);
        for (int t = 0; t < 32; ++t) if (c.ps->textureMask & (1u << t)) {
          auto tf = xenos::DecodeFetch(Field(stt, kFetchConstants + 24 * t));
          std::fprintf(stderr, "[nier-trace]   T%d base %08X %ux%u fmt %u resolvida %d\n", t, tf.base, tf.width, tf.height, unsigned(tf.format), int(g_resolved.count(TexKey(tf)) != 0));
        }
      }
      if (HalfParticlesOn()) {
        const bool mainTarget = !g_redirects[i].key;
        if (mainTarget && HalfSoft(work, c)) {
          const uint64_t key = TargetKeyOf(work.blob.data() + c.state);
          if (g_runOpen && g_runKey != key) RunClose(work);
          if (!g_runOpen) RunOpen(key);
#ifdef NIER_RENDER_VULKAN
          nxgl::SetCoverageTag(g_covFrame ? std::min(g_runIdx, 15) : -1);
#endif
          g_halfRoute = g_runHalf; ++g_draws; ++frameDraws; ReplayDraw(work, c, g_redirects[i]); g_halfRoute = false;
#ifdef NIER_RENDER_VULKAN
          nxgl::SetCoverageTag(-1);
#endif
          continue;
        }
        if (g_runOpen && mainTarget && HalfOverNoZ(work, c) && TargetKeyOf(work.blob.data() + c.state) == g_runKey) {
          ++g_draws; ++frameDraws;
          if (g_runHalf) { g_halfDeferred.push_back(i); ++g_half.deferred; }
          else ReplayDraw(work, c, g_redirects[i]);
          continue;
        }
        if (g_runOpen) RunClose(work);
      }
      ++g_draws; ++frameDraws; ReplayDraw(work, c, g_redirects[i]);
    }
  }
  RunClose(work);
  g_runIdx = 0;
  g_copiesSkipped += uint32_t(g_pendingCopies.size());
  g_pendingCopies.clear();
  return frameDraws;
}
// Inicialização GL da thread de render (também usada pelo nier_replay_bench).
void RenderInitGl() {
#ifdef NIER_RENDER_VULKAN
  if (xenos::ParallelTextureDecode()) xenos::TextureDecoders();
#endif
  CreateBlit();
  InitStreamBuffers();
  const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  std::string extensionList = std::string(" ") + (extensions ? extensions : "") + " ";
  g_vertexHalf.store(extensionList.find(" GL_OES_vertex_half_float ") != std::string::npos);
  std::fprintf(stderr, "[nier-buffers] cache %s; vertex_half_float %d; CPU/GL cache budget 64 MiB each\n",
               ReferenceBuffers() ? "reference/off" : "on", int(g_vertexHalf.load()));
  GLint vsUniforms = 0, fsUniforms = 0;
  glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS, &vsUniforms);  // LEVE_OK: inicialização da thread de render, uma vez
  g_vsUniformVectors = vsUniforms > 0 ? vsUniforms : 256;
  {
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));  // LEVE_OK: inicialização
    bool mali = renderer && std::strstr(renderer, "Mali");
    g_mali = mali;
    // C1-G3: na Mali (tiler) o pré-passe de profundidade só dobra o custo de vértice; mapa de sombra desligado
    // (efeito pode reduzir, regra do dono); desenhos opacos ordenados por programa. NIER_PREPASS=1 / NIER_SHADOW=1 /
    // NIER_NO_SORT=1 invertem; no PC NIER_MALI_LIKE=1 aplica os mesmos padrões para prova.
    bool maliLike = mali || std::getenv("NIER_MALI_LIKE");
    g_skipPrepass = maliLike && !std::getenv("NIER_PREPASS");
    g_skipShadow = maliLike && !std::getenv("NIER_SHADOW");
    g_sortByProgram = maliLike && !std::getenv("NIER_NO_SORT");
    g_frameskipAuto = false;  // H3 no .164: auto derrubou os desenhados/s (CPU disputada); padrão 1, NIER_FRAMESKIP=auto|2|3|4 liga
    // Ordem do dono (07/11): na Mali a resolução interna padrão é 640x360 (nunca abaixo de 640 de largura);
    // NIER_RENDER_WIDTH continua valendo quando dado. glDiscardFramebufferEXT na Mali só com NIER_DISCARD=1
    // (F13: quadrados pretos e retângulo de quadro antigo = conteúdo indefinido pelo driver).
    if (mali && !std::getenv("NIER_RENDER_WIDTH")) { g_config.renderWidth = 640; g_config.renderHeight = 360; }
    g_config.renderWidth = std::max(g_config.renderWidth, 640);
    g_config.renderHeight = std::max(g_config.renderHeight, g_config.renderWidth * 9 / 16);
#ifdef NIER_RENDER_VULKAN
    g_discardColor = g_discard;
#endif
    if (mali && !std::getenv("NIER_DISCARD")) g_discard = nullptr;
  }
  glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, &fsUniforms);  // LEVE_OK: inicialização da thread de render, uma vez
  std::fprintf(stderr, "[nier-gl] GLES2 na thread de render: %s / %s; interno %dx%d; uniformes VS %d FS %d; depth24 %d\n",
               reinterpret_cast<const char*>(glGetString(GL_RENDERER)), reinterpret_cast<const char*>(glGetString(GL_VERSION)),
               g_config.renderWidth, g_config.renderHeight, vsUniforms, fsUniforms, int(g_depth24));
}
void DrawThreadPriority() {
  static const int nice = std::getenv("NIER_DRAW_NICE") ? std::atoi(std::getenv("NIER_DRAW_NICE")) : 0;
  if (!nice) return;
  const int tid = int(syscall(SYS_gettid));
  setpriority(PRIO_PROCESS, id_t(tid), nice);
  static std::atomic<unsigned> n{0};
  nier_draw_tids[n++ % 4] = tid;  // thread_policy.cpp não mexe em quem desenha
}
void RenderThread() {
  DrawThreadPriority();
  if (UsingPbuffer()) {
    if (!eglMakeCurrent(g_eglDisplay, g_eglSurface, g_eglSurface, g_eglContext)) { std::fprintf(stderr, "[nier-gl] eglMakeCurrent falhou\n"); return; }
  } else {
    if (!SDL_GL_MakeCurrent(g_window, g_context)) { std::fprintf(stderr, "[nier-gl] contexto: %s\n", SDL_GetError()); return; }
    SDL_GL_SetSwapInterval(1);
  }
  RenderInitGl();
  Frame work;
  auto last = Clock::now();
  for (;;) {
    {
      std::unique_lock lock(g_queueMutex);
      g_queueCv.wait(lock, [] { return g_hasQueuedFrame || g_quit; });
      if (g_quit) break;
      std::swap(work,g_inflight);
      g_hasQueuedFrame = false;
      g_renderingFrame = true;
    }
    g_queueCv.notify_all();
    auto tr = Clock::now();
    const double stall = StallThreshold();
    const double textureStart = g_textureMs, decodeStart = g_decodeMs, uploadStart = g_uploadMs, signatureStart = g_sigMs;
#ifdef NIER_RENDER_VULKAN
    const double pipelineStart = stall > 0 ? nxgl::PipelineCreateMs() : 0;
    const uint64_t submitsStart = stall > 0 ? nxgl::QueueSubmits() : 0;
#endif
    static bool abCycle = std::getenv("NIER_AB_CYCLE") != nullptr;
    static int abPeriod = std::getenv("NIER_AB_PERIOD") ? std::max(2, std::atoi(std::getenv("NIER_AB_PERIOD"))) : 6;
    static Clock::time_point abStart{}; static bool abOn = false;
    if (abCycle) {
      if (!abOn) { size_t d = 0; for (const auto& c : work.cmds) if (c.kind == Kind::Draw && !c.up) ++d; if (d >= 50) { abOn = true; abStart = Clock::now(); } }
      g_abMode = abOn ? int(std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - abStart).count() / abPeriod) % 17 : 0;
    }
    bool dumping = FrameDumpWanted(work);
    if (dumping) BeginDump();
    uint32_t frameDraws = ReplayFrameCore(work);
    if (dumping) EndDump(work);
    AuditBufferImage(work);
    if (GlProfile()) { auto tf = Clock::now(); glFinish(); g_pFinish += Ms(tf, Clock::now()); }  // LEVE_OK: perfil opt-in (NIER_GL_PROFILE) para medir a GPU
    auto tp = Clock::now();
    g_replayMs += std::chrono::duration<double, std::milli>(tp - tr).count();
    for (auto& [k, t] : g_targets) if (t.clearedFrame == g_frames.load()) DiscardDepth(t.fbo, t.depth);
#ifdef NIER_RENDER_VULKAN
    nxgl::SetSwapInterval(work.presentInterval ? int(work.presentInterval) : 1);
#endif
    PresentToWindow();
    InvalidateGl();
    g_depthKeep.clear();  // apresentação (e auditoria opt-in) mexem no estado fora do cache
    auto now = Clock::now();
    if (abCycle && abOn) {  // por modo: replay+apresentação (só thread GL; não inclui espera pelo jogo)
      static int lastMode = -1; static double sum = 0; static int frames = 0; static Clock::time_point modeStart = now;
      static uint64_t cpuStart = 0;
      if (g_abMode != lastMode) {
        timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); uint64_t cpuNow = uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
        if (lastMode >= 0 && frames) std::fprintf(stderr, "[nier-ab] modo %d %s: %d quadros em %.1f s, replay+apresentação %.1f ms/quadro, CPU da thread GL %.1f ms/quadro\n", lastMode, kAbNames[lastMode], frames, std::chrono::duration<double>(now - modeStart).count(), sum / frames, (cpuNow - cpuStart) / 1e6 / frames);
        lastMode = g_abMode; sum = 0; frames = 0; modeStart = now; cpuStart = cpuNow;
      }
      sum += std::chrono::duration<double, std::milli>(now - tr).count(); ++frames;
    }
    g_swapMs += std::chrono::duration<double, std::milli>(now - tp).count();
    g_lastFrameMs = std::chrono::duration<double, std::milli>(now - last).count();
    if (stall > 0 && Ms(last, now) >= stall && work.queuedAt != Clock::time_point{}) {
      double pipelineMs = 0;
      uint64_t submits = 0;
#ifdef NIER_RENDER_VULKAN
      pipelineMs = nxgl::PipelineCreateMs() - pipelineStart;
      submits = nxgl::QueueSubmits() - submitsStart;
#endif
      std::fprintf(stderr, "[nier-stall] frame=%llu t=%.6f interval=%.2f idle=%.2f game=%.2f queue_wait=%.2f queued=%.2f replay=%.2f program=%.2f pipeline=%.2f texture=%.2f decode=%.2f upload=%.2f hash=%.2f present=%.2f submits=%llu\n",
                   static_cast<unsigned long long>(g_frames.load() + 1),
                   std::chrono::duration<double>(now.time_since_epoch()).count(), Ms(last, now),
                   Ms(last, tr), work.producerMs, work.queueWaitMs, Ms(work.queuedAt, tr),
                   Ms(tr, tp), g_programMs, pipelineMs, g_textureMs - textureStart,
                   g_decodeMs - decodeStart, g_uploadMs - uploadStart, g_sigMs - signatureStart,
                   Ms(tp, now), static_cast<unsigned long long>(submits));
    }
    last = now;
    uint64_t n = ++g_frames;
    TrimGuestTextures(n);
    // Janela de log: 120 quadros ou 5 s, o que vier primeiro (a 1 fps no 3D, 120 quadros misturavam tudo);
    // médias divididas pelo número real de quadros da janela.
    static Clock::time_point windowStart = Clock::now(); static uint64_t windowFirst = 0;
    const uint64_t W = n - windowFirst;
    if (W >= 120 || (now - windowStart >= std::chrono::seconds(5) && W > 0))
    {
      std::fprintf(stderr, "[nier-gl] %llu quadros (janela %llu), %.2f ms, %u draws no quadro, %llu pulados (total), intervalo do jogo %u, programas %zu, texturas %zu, texturas %.2f ms/quadro (hash %.2f decod %.2f envio %.2f), replay %.2f swap %.2f espera do jogo %.2f ms/quadro, GL 0x%x\n",
                   (unsigned long long)n, (unsigned long long)W, g_lastFrameMs.load(), frameDraws, (unsigned long long)g_skipped.load(), work.presentInterval,
                   g_programs.size(), g_textures.size(), g_textureMs / double(W), g_sigMs / double(W), g_decodeMs / double(W), g_uploadMs / double(W), g_replayMs / double(W), g_swapMs / double(W), g_gameWaitNs.exchange(0) / (W * 1e6), GlProfile() ? glGetError() : 0u);  // LEVE_OK: glGetError só no perfil opt-in
      if (!g_skipReasons.empty()) {
        std::string line;
        for (auto& [r, n] : g_skipReasons) line += " | " + r + ": " + std::to_string(n);
        std::fprintf(stderr, "[nier-gl] motivos acumulados%s\n", line.c_str());
      }
      if (GlProfile())
        std::fprintf(stderr, "[nier-perfil] índices/quadro por passe: cor %.0f (%.1f desenhos), sombra %.0f (%.1f), pré-passe prof. %.0f (%.1f), pós %.0f (%.1f), recepção de sombra %.0f (%.1f); pulados na janela: pré-passe %llu, sombra %llu, recepção %llu; descartados por AABB %llu desenhos / %llu índices (avaliados %llu, sem padrão MVP %llu, sem dados %llu)\n",
                     g_idxByClass[0] / double(W), g_drawsByClass[0] / double(W), g_idxByClass[1] / double(W), g_drawsByClass[1] / double(W), g_idxByClass[2] / double(W), g_drawsByClass[2] / double(W), g_idxByClass[3] / double(W), g_drawsByClass[3] / double(W), g_idxByClass[4] / double(W), g_drawsByClass[4] / double(W), (unsigned long long)g_skippedPrepass, (unsigned long long)g_skippedShadow, (unsigned long long)g_skippedReceive, (unsigned long long)g_culledDraws, (unsigned long long)g_culledIndices, (unsigned long long)g_cullEval, (unsigned long long)g_cullNoPattern, (unsigned long long)g_cullNoData);
      if (GlProfile() && !g_topDraws.empty()) {
        std::vector<TopDraw> top = g_topDraws;
        std::partial_sort(top.begin(), top.begin() + std::min<size_t>(10, top.size()), top.end(), [](const TopDraw& a, const TopDraw& b) { return a.indices > b.indices; });
        static const char* cls[] = {"cor", "sombra", "pre-passe", "pos", "recepcao"};
        std::string line;
        for (size_t i = 0; i < top.size() && i < 10; ++i) { char b[112]; std::snprintf(b, sizeof b, " | %u idx %u vtx prim %u %s vs %06X (%d ops) ps %06X", top[i].indices, top[i].vertices, top[i].prim, cls[top[i].cls], top[i].vs, top[i].vsOps, top[i].ps); line += b; }
        std::fprintf(stderr, "[nier-perfil] top 10 desenhos da janela (%zu desenhos):%s\n", g_topDraws.size(), line.c_str());
        std::partial_sort(top.begin(), top.begin() + std::min<size_t>(10, top.size()), top.end(), [](const TopDraw& a, const TopDraw& b) { return uint64_t(a.vertices) * a.vsOps > uint64_t(b.vertices) * b.vsOps; });
        line.clear();
        for (size_t i = 0; i < top.size() && i < 10; ++i) { char b[112]; std::snprintf(b, sizeof b, " | %u vtx x %d ops vs %06X %s", top[i].vertices, top[i].vsOps, top[i].vs, cls[top[i].cls]); line += b; }
        std::fprintf(stderr, "[nier-perfil] top 10 VS por vértices x operações:%s\n", line.c_str());
        g_topDraws.clear();
      }
      {
        static Clock::time_point fsLast = Clock::now();
        double secs = std::chrono::duration<double>(Clock::now() - fsLast).count(); fsLast = Clock::now();
        uint64_t up = g_fsUpdates.exchange(0), dr = g_fsDropped.exchange(0);
        uint64_t rec = g_recordNs.exchange(0), th = g_triHits.exchange(0), tm = g_triMisses.exchange(0);
        if (W && !g_vtxByVs.empty()) {
          std::vector<std::pair<uint64_t, std::pair<uint64_t, uint64_t>>> v(g_vtxByVs.begin(), g_vtxByVs.end());
          std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
          uint64_t tot = 0; for (auto& e : v) tot += e.second.first;
          std::string t; char b[96];
          for (size_t i = 0; i < v.size() && i < 8; ++i) { std::snprintf(b, sizeof b, " %06llX:%.0fv/%.0fi/%dops", (unsigned long long)(v[i].first >> 40), v[i].second.first / double(W), v[i].second.second / double(W), g_vtxOps[v[i].first]); t += b; }
          std::fprintf(stderr, "[nier-vtx] vértices/quadro %.0f; top VS:%s\n", tot / double(W), t.c_str());
          g_vtxByVs.clear();
        }
        if (W) {
          std::fprintf(stderr, "[nier-agrupamento] %.1f desenhos/quadro de cenário agrupados: vértices na faixa %.0f -> %.0f (%.0f%%), %.1f chamadas; %zu malhas em cache; LOD índices %.0f -> %.0f\n",
                       g_clDraws / double(W), g_clVertsIn / double(W), g_clVertsDrawn / double(W), g_clVertsIn ? 100.0 * double(g_clVertsDrawn) / double(g_clVertsIn) : 0.0, g_clCalls / double(W), g_clusters.size(), g_clIdxIn / double(W), g_clIdxOut / double(W)); g_clIdxIn = g_clIdxOut = 0;
          std::fprintf(stderr, "[nier-agrupamento] recusas/quadro: classe %.1f tira %.1f semMVP %.1f pequeno %.1f IB %.1f VB %.1f malha %.1f\n", g_clWhy[0] / double(W), g_clWhy[1] / double(W), g_clWhy[2] / double(W), g_clWhy[3] / double(W), g_clWhy[4] / double(W), g_clWhy[5] / double(W), g_clWhy[6] / double(W));
          for (auto& w : g_clWhy) w = 0;
          if (!g_clNoMvp.empty()) { std::vector<std::pair<uint64_t, uint64_t>> v(g_clNoMvp.begin(), g_clNoMvp.end()); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
            std::string t; char b[64]; for (size_t i = 0; i < v.size() && i < 6; ++i) { std::snprintf(b, sizeof b, " %016llX:%.0fv", (unsigned long long)v[i].first, v[i].second / double(W)); t += b; }
            std::fprintf(stderr, "[nier-agrupamento] cenário sem MVP reconhecido (vértices/quadro):%s\n", t.c_str()); g_clNoMvp.clear(); }
          g_clDraws = g_clVertsIn = g_clVertsDrawn = g_clCalls = 0;
          std::fprintf(stderr, "[nier-exposicao] PC0 material %.4g %.4g %.4g | cópia de volta %u na janela, nível %u endereço %08X A,R,G,B %u %u %u %u | tarja %u desenhos, cor do vértice %.3g %.3g %.3g %.3g, textura 1x1 fmt %u texel RGBA %u %u %u %u%s\n",
                       g_expPc0[0], g_expPc0[1], g_expPc0[2], g_expRbCount, g_expRbLevel, g_expRbAddr, g_expRb[0], g_expRb[1], g_expRb[2], g_expRb[3],
                       g_barCount, g_barColor[0], g_barColor[1], g_barColor[2], g_barColor[3], g_barFmt, g_barTexel[0], g_barTexel[1], g_barTexel[2], g_barTexel[3], g_barDecoded ? "" : " (não decodificou)");
          g_expRbCount = 0; g_barCount = 0;
          std::fprintf(stderr, "[nier-lod] índices de cenário/quadro por distância (w): <5 %.0f, 5-10 %.0f, 10-20 %.0f, 20-40 %.0f, 40-80 %.0f, 80-160 %.0f, 160-320 %.0f, >=320 %.0f; cortados por LOD %.0f\n",
                       g_lodHist[0] / double(W), g_lodHist[1] / double(W), g_lodHist[2] / double(W), g_lodHist[3] / double(W), g_lodHist[4] / double(W), g_lodHist[5] / double(W), g_lodHist[6] / double(W), g_lodHist[7] / double(W), g_lodCulledIdx / double(W));
          for (auto& h : g_lodHist) h = 0; g_lodCulledIdx = 0;
        }
        if (CaptureProfile()) { uint64_t ph[7]; for (int k = 0; k < 7; ++k) ph[k] = g_recPhaseNs[k].exchange(0);
          double u = up ? up * 1e6 : 1.0;
          static uint64_t lastHits = 0, lastMisses = 0, lastConv = 0;
          uint64_t h = g_bufferSnapshots.hits.load(), m = g_bufferSnapshots.misses.load(), cv = g_bufferSnapshots.converted.load();
          double upd = up ? double(up) : 1.0;
          std::fprintf(stderr, "[nier-captura] ms/update: shaders %.2f estado %.2f índices %.2f vértices(SnapshotInputs) %.2f IB+trace %.2f skin(início) %.2f outros %.2f | RecordDraw parede %.2f CPU-da-thread %.2f | cache de vértices/IB por update: acertos %.0f misses %.1f (conteúdo mudou %.1f, chave nova %.1f), reusos por conteúdo %.1f, convertidos %.0f KB\n",
                       ph[0] / u, ph[1] / u, ph[2] / u, ph[3] / u, ph[4] / u, ph[5] / u, ph[6] / u, rec / u, g_recordCpuNs.exchange(0) / u,
                       (h - lastHits) / upd, (m - lastMisses) / upd, g_bufferSnapshots.missChanged.exchange(0) / upd, g_bufferSnapshots.missNewKey.exchange(0) / upd,
                       g_bufferSnapshots.contentReuses.exchange(0) / upd, (cv - lastConv) / upd / 1024.0);
          lastHits = h; lastMisses = m; lastConv = cv; }
        std::fprintf(stderr, "[nier-frameskip] updates/s %.1f desenhados/s %.1f pulados %llu maior rajada %llu; triangulação em cache %llu acertos / %llu erros\n",
                     secs > 0 ? up / secs : 0.0, secs > 0 ? W / secs : 0.0, (unsigned long long)dr, (unsigned long long)g_fsMaxBurst.exchange(0),
                     (unsigned long long)th, (unsigned long long)tm);
      }
      if (GlProfile())
        std::fprintf(stderr, "[nier-perfil] ms/quadro: alvo+limpeza %.2f estado+programa+texturas %.2f buffers %.2f desenho %.2f resolve %.2f (%.1f/quadro, cópias pedidas %.1f feitas %.1f evitadas %.1f, alias %.1f, passes diretos %.1f com %.1f desenhos; binds de FBO %.1f, discards %.1f, alvos criados %u; por quadro: vec4 VC/PC %.0f, vec4 ossos %.0f, skinning CPU %.0f vtx em %.1f desenhos %.2f ms (no worker; espera da thread GL %.2f ms; conversões %.2f ms, %.1f misses, %.0f vtx), VS com índice dinâmico de uniforme %.1f desenhos / %.0f vtx / %.0f idx, índices %.0f, trocas de programa %.1f, programas ligados %llu) glFinish(GPU) %.2f\n",
                     g_pTarget / double(W), g_pState / double(W), g_pBuffers / double(W), g_pDraw / double(W), g_pResolve / double(W), g_resolves / double(W), g_resolveCopies / double(W), g_copiesDone / double(W), g_copiesSkipped / double(W), g_aliases / double(W), g_directPasses / double(W), g_directDraws / double(W), g_fboBinds / double(W), g_discards / double(W), g_targetCreates, g_vec4Sent / double(W), g_vtVec4Sent / double(W), g_skinnedVertices / double(W), g_skinnedDraws / double(W), g_skinMs / double(W), g_skinWaitMs / double(W), g_convNs.exchange(0) / (W * 1e6), g_convMisses.exchange(0) / double(W), g_convVertices.exchange(0) / double(W), g_relDraws / double(W), g_relVertices / double(W), g_relIndices / double(W), g_indicesDrawn / double(W), g_programSwitches / double(W), (unsigned long long)g_programsLinked, g_pFinish / double(W));
      g_copiesDone = g_copiesSkipped = 0; g_aliases = g_directPasses = g_directDraws = 0; g_fboBinds = g_discards = 0; g_targetCreates = 0; for (auto& v : g_idxByClass) v = 0; for (auto& v : g_drawsByClass) v = 0; g_skippedPrepass = g_skippedShadow = g_skippedReceive = 0; g_culledDraws = g_culledIndices = g_cullEval = g_cullNoPattern = g_cullNoData = 0; g_vec4Sent = g_vtVec4Sent = g_indicesDrawn = g_programsLinked = g_programSwitches = 0; g_skinnedVertices = g_skinnedDraws = 0; g_skinMs = 0; g_skinWaitMs = 0; g_relDraws = g_relVertices = g_relIndices = 0;
      std::fprintf(stderr, "[nier-buffers] frame %llu CPU hits %llu misses %llu; GL hits %llu uploads %llu bytes %llu resident %zu\n",
                   (unsigned long long)n, (unsigned long long)g_bufferSnapshots.hits.load(),
                   (unsigned long long)g_bufferSnapshots.misses.load(), (unsigned long long)g_bufferHits,
                   (unsigned long long)g_bufferUploads, (unsigned long long)g_bufferUploadBytes, g_bufferObjectBytes);
      static uint64_t lastMiss = 0, lastCreate = 0, lastStream = 0, lastBytes = 0;
      uint64_t misses = g_bufferSnapshots.misses.load();
      std::fprintf(stderr, "[nier-perfil] buffers/quadros: misses %.2f criacoes %.2f static_uploads %.2f stream_uploads %.2f stream_bytes %.0f\n",
        double(misses-lastMiss)/120, double(g_bufferUploads-lastCreate)/120, double(g_bufferUploads-lastCreate)/120,
        double(g_streamUploads-lastStream)/120, double(g_streamBytes-lastBytes)/120);
      lastMiss=misses;lastCreate=g_bufferUploads;lastStream=g_streamUploads;lastBytes=g_streamBytes;
      g_pTarget = g_pState = g_pBuffers = g_pDraw = g_pFinish = g_pResolve = 0; g_resolves = g_resolveCopies = 0;
      g_textureMs = g_sigMs = g_decodeMs = g_uploadMs = g_replayMs = g_swapMs = 0;
      windowStart = now; windowFirst = n;
    }
    work.Clear();
    {
      std::lock_guard lock(g_queueMutex);
      // Preserve a newer complete frame queued while this one was drawn.
      // The empty storage goes back to the producer only when the slot is free.
      if (!g_hasQueuedFrame) std::swap(work,g_inflight);
      g_renderingFrame = false;
    }
    g_queueCv.notify_all();
    // These caches belong to the render thread. The guest can already submit
    // its next command buffer while expired Vulkan resources are retired.
    // 1 em 32 quadros: conferir a validade de milhares de buffers custava ~1/3 desta thread. Acima do orçamento, na hora.
    if (g_frames.load() % 32 == 0 || g_bufferObjectBytes > (64u << 20)) { TrimBufferObjects(); TrimClusters(); }
  }
  TrimBufferObjects(true);
  for (auto& slot : g_streamSlots) { glDeleteBuffers(1, &slot.vertex); glDeleteBuffers(1, &slot.index); }
  if (g_window) SDL_GL_MakeCurrent(g_window, nullptr);
}

// Converte os inputs do VS para float4 no blob. Vértices [first, first+count).
void ReportVertexFetch(const VertexInput& in) {
  static std::set<uint32_t> reported;
  if (reported.insert(in.format).second)
    std::fprintf(stderr, "[nier-vfetch] formato %u, slot %u, stride %u, offset %u\n",
                 unsigned(in.format), unsigned(in.slot), unsigned(in.stride), unsigned(in.offset));
}

bool SnapshotInputs(Cmd& c, const uint8_t* state, int64_t first, uint32_t count, const uint8_t* upData, uint32_t upStride) {
  c.inputCount = uint32_t(std::min<size_t>(c.vs->inputs.size(), kMaxInputs));
  c.vertexCount = count;
  // Cópia local das fetch constants de vértice: `state` pode apontar para dentro de g_building.blob, que é
  // realocado pelos Append abaixo (ponteiro pendurado -> SIGSEGV em laço no tratador do runtime, 07/11).
  uint8_t frozenFetch[96 * 8];
  const uint8_t* vfetch = Field(state, kFetchConstants);
  const bool cachedInputs = !ReferenceBuffers() && !c.up;
  if (!cachedInputs) {
    std::memcpy(frozenFetch, vfetch, sizeof frozenFetch);
    vfetch = frozenFetch;
  }
  if (cachedInputs && g_bufferSnapshots.lean && first >= 0) {  // pede à memória os nós do cache deste desenho antes de conferi-los
    buffers::Key keys[kMaxInputs]; const uint8_t* sources[kMaxInputs];
    const bool half = g_vertexHalf.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < c.inputCount; ++i) {
      const VertexInput& in = c.vs->inputs[i];
      const uint8_t* vf = vfetch + std::min<uint32_t>(in.slot, 95) * 8;
      const uint8_t* b = Physical(BE32(vf) & ~3u, 4);
      sources[i] = nullptr;
      if (!b) continue;
      b += size_t(first) * in.stride * 4;
      keys[i] = buffers::Cache::VertexKey(in, b, BE32(vf + 4) & 3, count, half);
      sources[i] = b + size_t(in.offset) * 4;
      g_bufferSnapshots.PrefetchSlot(keys[i]);
    }
    for (uint32_t i = 0; i < c.inputCount; ++i) if (sources[i]) g_bufferSnapshots.PrefetchNode(keys[i], sources[i]);
  }
  for (uint32_t i = 0; i < c.inputCount; ++i) {
    VertexInput in = c.vs->inputs[i];
    const uint8_t* base;
    uint32_t endian;
    if (upData && in.slot == 95) {          // BeginVertices: stream 0 vem da memória da CPU, 8in32
      in.stride = upStride / 4;
      base = upData; endian = 2;
    } else {
      const uint8_t* vf = vfetch + std::min<uint32_t>(in.slot, 95) * 8;
      uint32_t address = PhysicalOf(BE32(vf) & ~3u), size = ((BE32(vf + 4) >> 2) & 0xFFFFFF) * 4;
      endian = BE32(vf + 4) & 3;
      // Faixa em 64 bits e com sinal: baseVertex negativo ou grande não pode dar a volta (SIGSEGV em 07/11).
      int64_t start = first * int64_t(in.stride) * 4 + int64_t(in.offset) * 4;
      int elementBytes = (in.format == 57) ? 12 : (in.format == 38 || in.format == 35) ? 16 : (in.format == 26 || in.format == 32 || in.format == 34 || in.format == 37) ? 8 : 4;
      int64_t end = (first + int64_t(count) - 1) * int64_t(in.stride) * 4 + int64_t(in.offset) * 4 + elementBytes;
      if (!size || first < 0 || start < 0 || end > int64_t(size)) {
        if (std::getenv("NIER_VERTEX_LAYOUT_TRACE")) {
          static std::set<std::pair<uint64_t, uint32_t>> seen;
          if (seen.emplace(c.vs->key,i).second)
            std::fprintf(stderr, "[nier-vfetch] faixa vs=%016llx ps=%016llx attr=%u slot=%u fmt=%u stride=%u offset=%u first=%lld count=%u size=%u end=%lld\n", (unsigned long long)c.vs->key,(unsigned long long)c.ps->key,i,in.slot,in.format,in.stride,in.offset,(long long)first,count,size,(long long)end);
        }
        RecordSkip("stream de vértice fora do buffer");
        return false;
      }
      base = Physical(address, size);
      if (!base) { RecordSkip("stream de vértice sem memória"); return false; }
      base += size_t(first) * in.stride * 4;
    }
    if (cachedInputs) {
      c.vertexData[i] = g_bufferSnapshots.Vertex(in, base, endian, count, g_vertexHalf.load(), g_bufferRecordingFrame);
      if (!c.vertexData[i]) { ReportVertexFetch(in); RecordSkip("formato de vfetch não suportado"); return false; }
      g_building.bufferBytes += c.vertexData[i]->raw.size() + c.vertexData[i]->bytes.size();
      continue;
    }
    c.inputs[i] = Append(g_building, nullptr, size_t(count) * 16);
    if (!ConvertInput(in, base, endian, 0, count, reinterpret_cast<float*>(g_building.blob.data() + c.inputs[i]))) {
      ReportVertexFetch(in);
      RecordSkip("formato de vfetch não suportado");
      return false;
    }
  }
  return true;
}

// NIER_RENDER_TRACE=N: descreve os N primeiros desenhos (diagnóstico).
int TraceBudget() { static int n = std::getenv("NIER_RENDER_TRACE") ? std::atoi(std::getenv("NIER_RENDER_TRACE")) : 0; return n; }
std::atomic<int> g_traced{0};
std::atomic<uint64_t> g_presented{0};
std::atomic<long long> g_traceFrame{std::getenv("NIER_RENDER_TRACE_FRAME") ? std::atoll(std::getenv("NIER_RENDER_TRACE_FRAME")) : -1};
bool TraceThisFrame() {
  long long f = g_traceFrame.load();
  return f >= 0 && g_presented.load() == uint64_t(f);
}
void TraceDraw(const Cmd& c, const uint8_t* state, uint32_t primitive, uint32_t count, bool indexed) {
  if (!TraceThisFrame() && (TraceBudget() <= 0 || g_traced.fetch_add(1) >= TraceBudget())) return;
  float vp[6]; for (int i = 0; i < 6; ++i) vp[i] = BEF(Field(state, kViewport + 4 * i));
  std::fprintf(stderr, "[nier-trace] draw prim %u n %u idx %d vs %016llX ps %016llX surf %08X color %08X vport %.1f %.1f %.1f %.1f %.3f %.3f blend %08X depth %08X mode %08X vte %08X cc %08X mask %08X\n",
               primitive, count, int(indexed), (unsigned long long)c.vs->key, (unsigned long long)c.ps->key,
               BE32(Field(state, kSurfaceInfo)), BE32(Field(state, kColorInfo)), vp[0], vp[1], vp[2], vp[3], vp[4], vp[5],
               BE32(Field(state, kBlendControl)), BE32(Field(state, kDepthControl)), BE32(Field(state, kModeControl)),
               BE32(Field(state, 0x294C)), BE32(Field(state, kColorControl)), BE32(Field(state, 0x28DC)));
  for (uint32_t i = 0; i < c.inputCount; ++i) {
    const auto& in = c.vs->inputs[i];
    float decoded[8] = {};
    const float* v = reinterpret_cast<const float*>(g_building.blob.data() + c.inputs[i]);
    if (c.vertexData[i]) {
      const auto& data = *c.vertexData[i];
      ConvertInput(data.input, data.raw.data(), data.endian, 0, std::min(2u, c.vertexCount), decoded);
      v = decoded;
    }
    std::fprintf(stderr, "[nier-trace]   a%u slot %u fmt %u off %u stride %u v0 (%g %g %g %g) v1 (%g %g %g %g)\n", i, in.slot, in.format, in.offset, in.stride,
                 v[0], v[1], v[2], v[3], c.vertexCount > 1 ? v[4] : 0, c.vertexCount > 1 ? v[5] : 0, c.vertexCount > 1 ? v[6] : 0, c.vertexCount > 1 ? v[7] : 0);
  }
  for (int r = 0; r < 4; ++r) {
    const uint8_t* k = Field(state, kVertexConstants + 16 * r);
    std::fprintf(stderr, "[nier-trace]   VC%d %g %g %g %g\n", r, BEF(k), BEF(k + 4), BEF(k + 8), BEF(k + 12));
  }
  for (int t = 0; t < 32; ++t) if ((c.ps->textureMask | c.vs->textureMask) & (1u << t)) {
    const uint8_t* f = Field(state, kFetchConstants + 24 * t);
    auto tf = xenos::DecodeFetch(f);
    std::fprintf(stderr, "[nier-trace]   T%d words %08X %08X %08X %08X %08X %08X fmt %u %ux%u base %08X tiled %d endian %u dim %u pitch %u\n", t,
                 BE32(f), BE32(f + 4), BE32(f + 8), BE32(f + 12), BE32(f + 16), BE32(f + 20), tf.format, tf.width, tf.height, tf.base, int(tf.tiled), tf.endian, tf.dimension, tf.pitch);
  }
}

// Estado do device copiado NO BeginVertices: até o jogo fechar o bloco ele já pode ter trocado textura e
// constantes para o desenho seguinte.
struct PendingUP { uint32_t device = 0, primitive = 0, count = 0, stride = 0, data = 0; const GuestShader* vs = nullptr; const GuestShader* ps = nullptr; std::vector<uint8_t> state; } g_pendingUP;
void RecordDrawUPImpl(uint32_t device, uint32_t primitive, uint32_t vertexCount, const uint8_t* data, uint32_t stride, const PendingUP* frozen);
void FlushPendingUP() {
  if (!g_pendingUP.data) return;
  uint32_t address = g_pendingUP.data;
  g_pendingUP.data = 0;
  if (const uint8_t* data = Virtual(address, g_pendingUP.count * g_pendingUP.stride))
    RecordDrawUPImpl(g_pendingUP.device, g_pendingUP.primitive, g_pendingUP.count, data, g_pendingUP.stride, &g_pendingUP);
}

bool PrepareShaders(Cmd& c, uint32_t device) {
  if (!TranslatorAvailable()) { RecordSkip("tradutor de shaders ausente (dependência privada)"); return false; }
  c.vs = VertexShaderFor(device, Virtual);
  c.ps = PixelShaderFor(device, Virtual);
  if (MaterialAudit() && (!c.vs || !c.ps || !c.vs->ok || !c.ps->ok)) {
    AuditShaderFailure(c.vs, "VS");
    AuditShaderFailure(c.ps, "PS");
  }
  if (!c.vs || !c.ps) { RecordSkip("shader do device ilegível"); return false; }
  if (!c.vs->ok || !c.ps->ok) { RecordSkip("shader não traduzido"); return false; }
  return true;
}
}  // namespace

bool Init(const Config& config, const GuestMemory& memory) {
  g_config = config;
  g_config.renderWidth = std::max(g_config.renderWidth, 640);  // regra: interno nunca abaixo de 640
  g_config.renderHeight = std::max(g_config.renderHeight, g_config.renderWidth * 9 / 16);
  g_mem = memory;
  if (g_config.shaderDir) SetShaderDumpDir(g_config.shaderDir);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);  // profundidade fica nos FBOs internos
#ifdef NIER_RENDER_VULKAN
  g_window = nullptr;  // Vulkan (nxgl): quadro padrão próprio; a tela vem da ponte de apresentação do nxgl
#else
  g_window = std::getenv("NIER_RENDER_PBUFFER") ? nullptr : SDL_CreateWindow("NieR", 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
#endif
  if (!g_window || !(g_context = SDL_GL_CreateContext(g_window))) {
    if (g_window) { std::fprintf(stderr, "[nier-gl] janela/contexto SDL: %s; tentando EGL pbuffer\n", SDL_GetError()); SDL_DestroyWindow(g_window); g_window = nullptr; }
    if (!CreatePbuffer()) { std::fprintf(stderr, "[nier-gl] EGL pbuffer falhou (0x%x)\n", eglGetError()); return false; }
    std::fprintf(stderr, "[nier-gl] sem janela: EGL pbuffer 1280x720\n");
  } else {
    SDL_GL_MakeCurrent(g_window, nullptr);  // a thread de render assume o contexto
  }
  g_quit = g_hasQueuedFrame = g_renderingFrame = false;
  g_thread = std::thread(RenderThread);
  g_enabled = true;
  std::fprintf(stderr, "[nier-gl] renderizador ligado; tradutor %s\n", TranslatorAvailable() ? "presente" : "AUSENTE");
  return true;
}

void Shutdown() {
  if (!g_enabled.exchange(false)) return;
  { std::lock_guard lock(g_queueMutex); g_quit = true; }
  g_queueCv.notify_all();
  if (g_thread.joinable()) g_thread.join();
  if (g_context) SDL_GL_DestroyContext(g_context);
  if (g_window) SDL_DestroyWindow(g_window);
  g_context = nullptr; g_window = nullptr;
  g_building.Clear(); g_inflight.Clear(); g_bufferSnapshots.Clear();
}

bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }
const Config& Settings() { return g_config; }

// C1-H3: cache de triangulação na thread de captura. Malhas estáticas mandam o mesmo IB todo quadro: a chave é
// (endereço físico, contagem, 16/32 bits, primitiva) e a validação é memcmp dos bytes brutos (muito mais barato que
// trocar bytes + triangular ~550 mil índices/quadro no A53). NIER_NO_TRI_CACHE=1 desliga (A/B).
struct TriCacheEntry { uint64_t used = 0, revision = 0, checked = 0; uint32_t stable = 0; std::vector<uint8_t> raw; std::vector<uint16_t> tri; uint32_t lo = 0, hi = 0; GLenum mode = GL_TRIANGLES; };
std::unordered_map<uint64_t, TriCacheEntry> g_triCache;
uint64_t g_triRevision = 0;
// C1-H4: inicia o skinning do desenho recém-gravado (thread do jogo). st = estado copiado deste comando.
uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
  for (size_t i = 0; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); h = (h ^ w) * 1099511628211ull; }
  return h;
}
std::unordered_map<uint64_t, int> g_skinDedupe; uint64_t g_skinDedupeFrame = ~0ull;
void StartSkinJob(Cmd& c, const uint8_t* st) {
  c.skinJob = -1;
  if (!CpuSkin() || c.up || !c.vs || !c.ps) return;
  static bool noVtf = std::getenv("NIER_NO_VTF") != nullptr;
  static int threads = [] {
    int n = std::getenv("NIER_SKIN_THREADS") ? std::atoi(std::getenv("NIER_SKIN_THREADS")) : 1;
    n = std::clamp(n, 1, 4);
    for (int i = 0; i < n; ++i) std::thread(SkinWorker).detach();
    return n;
  }();
  (void)threads;
  auto job = std::make_shared<SkinJob>();
  if (c.vs->textureMask && !noVtf && __builtin_popcount(c.vs->textureMask) == 1) {
    int a, b; if (!SkinInputs(c, a, b, nullptr, nullptr)) return;
    auto t = xenos::DecodeFetch(Field(st, kFetchConstants + 24 * __builtin_ctz(c.vs->textureMask)));
    if (t.format != xenos::k32323232Float || t.height != 1 || t.tiled) return;
    const uint8_t* pal = Physical(t.base, t.width * 16);
    if (!pal) return;
    job->kind = 1; job->pal.assign(pal, pal + size_t(t.width) * 16); job->palWidth = t.width; job->palEndian = t.endian;
  } else if (c.vs->relativeConstants) {
    const RelSkinInfo& ri = RelSkinFor(c.vs);
    int a, b; std::vector<int> pi, di;
    if (!ri.ok || !RelSkinInputs(c, ri, a, b, pi, di)) return;
    const uint8_t* bank = Field(st, kVertexConstants);
    job->kind = 2; job->pal.assign(bank, bank + 256 * 16); job->relBase = ri.base; job->relBones = ri.bones;
  } else return;
  // mesma malha + mesma paleta no mesmo quadro: um job só
  if (g_skinDedupeFrame != g_presented.load()) { g_skinDedupe.clear(); g_skinDedupeFrame = g_presented.load(); }
  uint64_t key = Fnv(job->pal.data(), job->pal.size(), uint64_t(job->kind) * 0x9E3779B97F4A7C15ull ^ c.vs->key);
  for (uint32_t i = 0; i < c.inputCount; ++i) key = (key ^ (c.vertexData[i] ? c.vertexData[i]->serial : 0)) * 1099511628211ull;
  key = (key ^ c.vertexCount) * 1099511628211ull;
  auto hit = g_skinDedupe.find(key);
  if (hit != g_skinDedupe.end() && size_t(hit->second) < g_building.skinJobs.size()) { c.skinJob = hit->second; return; }
  job->cmd = c;
  c.skinJob = int(g_building.skinJobs.size());
  g_building.skinJobs.push_back(job);
  g_skinDedupe[key] = c.skinJob;
  { std::lock_guard<std::mutex> lk(g_skinMx); g_skinQueue.push_back(job); }
  g_skinCv.notify_one();
}
void SnapPalette(Cmd& c) {
  if (CpuSkin() || c.up || !c.vs || __builtin_popcount(c.vs->textureMask) != 1 || (!PalSnapMode() && !PalProbe())) return;
  auto t = xenos::DecodeFetch(Field(g_building.blob.data() + c.state, kFetchConstants + 24 * __builtin_ctz(c.vs->textureMask)));
  if (t.format != xenos::k32323232Float || t.height != 1 || t.tiled) return;
  const uint32_t base = PhysicalOf(t.base), bytes = t.width * 16;
  const uint8_t* src = Physical(base, bytes);
  if (!src) return;
  for (size_t i = g_building.pals.size(); i-- > 0;)
    if (g_building.pals[i].base == base && g_building.pals[i].bytes == bytes) {
      if (!std::memcmp(g_building.blob.data() + g_building.pals[i].at, src, bytes)) { c.pal = int(i); return; }
      break;  // o jogo reescreveu a mesma paleta no meio do quadro: cópia nova
    }
  PalSnap s; s.base = base; s.bytes = bytes; s.at = Append(g_building, src, bytes);
  if (PalProbe()) s.recHash = PalHash(src, bytes);
  c.pal = int(g_building.pals.size());
  g_building.pals.push_back(s);
}
void FinishPalettes() {  // fim do quadro, antes de ele entrar na fila
  if (!PalProbe() && PalSnapMode() != 2) return;
  for (auto& s : g_building.pals) {
    const uint8_t* src = Physical(s.base, s.bytes);
    if (!src) continue;
    if (PalProbe()) s.endHash = PalHash(src, s.bytes);
    if (PalSnapMode() == 2) std::memcpy(g_building.blob.data() + s.at, src, s.bytes);
  }
}
// Parede e CPU da própria thread: diferença grande = thread do jogo preemptada (núcleos disputados), não custo do código.
struct RecordTimer {
  bool enabled = CaptureProfile();
  Clock::time_point start{}, phase{};
  uint64_t cpu = 0;
  RecordTimer() {
    if (!enabled) return;
    phase = start = Clock::now();
    cpu = ThreadCpuNs();
  }
  void Mark(int index) {
    if (!enabled) return;
    auto now = Clock::now();
    g_recPhaseNs[index] += std::chrono::duration_cast<std::chrono::nanoseconds>(now - phase).count();
    phase = now;
  }
  ~RecordTimer() {
    if (!enabled) return;
    g_recordNs += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    g_recordCpuNs += ThreadCpuNs() - cpu;
  }
};
void LoadMaterialConstants(uint32_t device, uint32_t stage, uint32_t first, uint32_t count,
                           uint32_t object, uint32_t element) {
  if (stage > 1 || first >= 256 || !count || !object) return;
  count = std::min(count, 256u - first);
  const auto* descriptor = Virtual(object, 28);
  if (!descriptor) return;
  const uint64_t address = BE32(descriptor + 24) + uint64_t(element) * 16;
  if (address > UINT32_MAX) return;
  const auto* values = Virtual(uint32_t(address), count * 16);
  if (!values) return;
  std::lock_guard lock(g_materialMutex);
  auto& material = g_materialConstants[device];
  for (uint32_t i = 0; i < count; ++i) {
    const uint16_t index = uint16_t(stage * 256 + first + i);
    if (!material.present.test(index)) {
      material.present.set(index);
      material.touched.push_back(index);
    }
    std::memcpy(material.values[index].data(), values + i * 16, 16);
  }
}
void EndMaterialPass(uint32_t device) {
  std::lock_guard lock(g_materialMutex);
  auto it = g_materialConstants.find(device);
  if (it == g_materialConstants.end()) return;
  it->second.touched.clear();
  it->second.present.reset();
}

void RecordDraw(uint32_t device, uint32_t primitive, uint32_t baseVertex, uint32_t startIndex, uint32_t count, bool indexed) {
  RecordTimer recordTimer;
  static uint64_t calls = 0;
  if (++calls % 5000 == 0)
    std::fprintf(stderr, "[nier-jogo] %llu desenhos gravados; quadro atual %zu comandos %zu MB; apresentados %llu\n", (unsigned long long)calls,
                 g_building.cmds.size(), g_building.blob.size() >> 20, (unsigned long long)g_presented.load());
  FlushPendingUP();
  GuardBuilding();
  const uint8_t* state = Virtual(device + kStateBegin, kStateSize);
  if (!state || !count) return;
  Cmd c{Kind::Draw};
  recordTimer.Mark(6);
  if (!PrepareShaders(c, device)) return;
  recordTimer.Mark(0);
  c.state = AppendDrawState(g_building, state, c.vs, c.ps);
  ApplyMaterialConstants(device, g_building.blob.data() + c.state);
  recordTimer.Mark(1);
  const uint8_t* copy = g_building.blob.data() + c.state;
  g_srcIndices.clear();
  int64_t first = 0;
  uint32_t vertices = 0;
  const std::vector<uint16_t>* triCached = nullptr;
  uint64_t revision = 0;
  if (indexed) {
    // Objeto IB (+0x3144): palavra 0 bit 31 = índices de 32 bits; +0x18 = endereço dos dados.
    uint32_t ib = BE32(Field(copy, kIndexBuffer));
    const uint8_t* object = ib ? Virtual(ib, 0x20) : nullptr;
    if (!object) { RecordSkip("sem index buffer"); return; }
    bool is32 = BE32(object) & 0x80000000u;
    uint32_t address = BE32(object + 0x18), bytes = is32 ? 4 : 2;
    c.indexAddress = uint64_t(PhysicalOf(address)) + uint64_t(startIndex) * bytes;
    if(c.indexAddress+uint64_t(count)*bytes>0x20000000ull){RecordSkip("index buffer fora da memória física");return;}
    const uint8_t* src = Physical(uint32_t(c.indexAddress), count * bytes);
    if (!src) { RecordSkip("index buffer ilegível"); return; }
    static bool noTriCache = std::getenv("NIER_NO_TRI_CACHE") != nullptr;
    uint64_t triKey = (c.indexAddress * 0x9E3779B97F4A7C15ull) ^ (uint64_t(count) << 8) ^ (uint64_t(primitive) << 1) ^ uint64_t(is32);
    if (!noTriCache) {
      auto hit = g_triCache.find(triKey);
      if (hit != g_triCache.end()) hit->second.used = g_bufferRecordingFrame;
      bool same = hit != g_triCache.end() && hit->second.raw.size() == size_t(count) * bytes;
      if (same) {
        auto& e = hit->second;
        const size_t n = e.raw.size();
        // Índice parado há 60 quadros: confere 1/8 do conteúdo por quadro (tudo a cada 8); uma vez por quadro basta.
        static const bool fullCheck = std::getenv("NIER_FULL_CHECK") != nullptr;
        if (!fullCheck && e.stable >= 60 && n >= 512) {
          if (e.checked != g_bufferRecordingFrame) {
            const size_t part = n / 8, k = size_t(g_bufferRecordingFrame + (c.indexAddress >> 6)) % 8, from = k * part;
            same = std::memcmp(e.raw.data() + from, src + from, k == 7 ? n - from : part) == 0;
          }
        } else same = std::memcmp(e.raw.data(), src, n) == 0;
        if (same) { if (e.checked != g_bufferRecordingFrame) { e.checked = g_bufferRecordingFrame; if (e.stable < 1000) ++e.stable; } }
        else e.stable = 0;
      }
      if (same) {
        ++g_triHits;
        revision = hit->second.revision;
        triCached = &hit->second.tri; g_triMode = hit->second.mode;
        first = int64_t(int32_t(baseVertex)) + hit->second.lo; vertices = hit->second.hi - hit->second.lo + 1;
      }
    }
  }
  if (triCached) {
    // índices já triangulados (acerto do cache)
  } else if (indexed) {
    uint32_t ib = BE32(Field(copy, kIndexBuffer));
    const uint8_t* object = Virtual(ib, 0x20);
    bool is32 = BE32(object) & 0x80000000u;
    uint32_t address = BE32(object + 0x18), bytes = is32 ? 4 : 2;
    const uint8_t* src = Physical(uint32_t(c.indexAddress), count * bytes);  // normalized and range-checked above
    if(!src){RecordSkip("index buffer ilegível");return;}
    uint32_t lo = 0xFFFFFFFF, hi = 0;
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t v = is32 ? BE32(src + 4 * i) : uint32_t(src[2 * i]) << 8 | src[2 * i + 1];
      if ((!is32 && v == 0xFFFF) || v == 0xFFFFFFFF) { g_srcIndices.push_back(0xFFFFFFFFu); continue; }
      g_srcIndices.push_back(v);
      lo = std::min(lo, v); hi = std::max(hi, v);
    }
    if (lo > hi) return;
    if (hi - lo >= 65535) { RecordSkip("faixa de índices > 65535"); return; }
    for (auto& v : g_srcIndices) if (v != 0xFFFFFFFFu) v -= lo;
    first = int64_t(int32_t(baseVertex)) + lo; vertices = hi - lo + 1;
    if (!Triangulate(primitive, g_srcIndices, g_triIndices)) { RecordSkip("tipo de primitiva não suportado"); return; }
    static bool noTriCache = std::getenv("NIER_NO_TRI_CACHE") != nullptr;
    if (!noTriCache) {
      if (g_triCache.size() > 8192) g_triCache.clear();
      uint64_t triKey = (c.indexAddress * 0x9E3779B97F4A7C15ull) ^ (uint64_t(count) << 8) ^ (uint64_t(primitive) << 1) ^ uint64_t(is32);
      auto& e = g_triCache[triKey];
      revision = e.revision = ++g_triRevision;
      e.used = g_bufferRecordingFrame;
      e.stable = 0; e.checked = g_bufferRecordingFrame;
      e.raw.assign(src, src + size_t(count) * bytes); e.tri = g_triIndices; e.lo = lo; e.hi = hi; e.mode = g_triMode;
      ++g_triMisses;
    }
    triCached = &g_triIndices;
  } else {
    first = int64_t(int32_t(baseVertex)); vertices = count;
    for (uint32_t i = 0; i < count; ++i) g_srcIndices.push_back(i);
    if (!Triangulate(primitive, g_srcIndices, g_triIndices)) { RecordSkip("tipo de primitiva não suportado"); return; }
    triCached = &g_triIndices;
  }
  const std::vector<uint16_t>& tri = *triCached;
  if (tri.empty()) return;
  static int trace3d = std::getenv("NIER_RENDER_TRACE_3D") ? std::atoi(std::getenv("NIER_RENDER_TRACE_3D")) : 0;
  if (trace3d > 0 && indexed) {
    --trace3d;
    std::fprintf(stderr, "[nier-3d] prim %u n %u idx %d base %u start %u -> first %lld vertices %u inputs %zu vs %016llX ok %d ps ok %d\n",
                 primitive, count, int(indexed), baseVertex, startIndex, (long long)first, vertices, c.vs->inputs.size(),
                 (unsigned long long)c.vs->key, int(c.vs->ok), int(c.ps->ok));
    for (const auto& in : c.vs->inputs) std::fprintf(stderr, "[nier-3d]   slot %u fmt %u off %u stride %u\n", in.slot, in.format, in.offset, in.stride);
  }
  recordTimer.Mark(2);
  if (!SnapshotInputs(c, copy, first, vertices, nullptr, 0)) return;
  recordTimer.Mark(3);
  TraceDraw(c, g_building.blob.data() + c.state, primitive, count, indexed);
  c.indexCount = uint32_t(tri.size());
  c.prim = uint8_t(primitive);
  c.mode = g_triMode;
  if (ReferenceBuffers() || c.up) c.indices = Append(g_building, tri.data(), tri.size() * 2);
  else {
    c.indexData = g_bufferSnapshots.Indices(c.indexAddress, tri.data(), c.indexCount, g_bufferRecordingFrame, revision);
    g_building.bufferBytes += c.indexData->raw.size() + c.indexData->bytes.size();
  }
  recordTimer.Mark(4);
  StartSkinJob(c, g_building.blob.data() + c.state);
  SnapPalette(c);
  recordTimer.Mark(5);
  g_recordedBytes = g_building.blob.size();
  g_building.cmds.push_back(std::move(c));
}

void RecordBeginVertices(uint32_t device, uint32_t primitive, uint32_t vertexCount, uint32_t stride, uint32_t guestData) {
  FlushPendingUP();
  GuardBuilding();
  if (!guestData || !stride || !vertexCount || vertexCount > 65535) return;
  const uint8_t* state = Virtual(device + kStateBegin, kStateSize);
  if (!state) return;
  Cmd probe{Kind::Draw};
  if (!PrepareShaders(probe, device)) return;  // shaders também no momento do Begin
  g_pendingUP.device = device; g_pendingUP.primitive = primitive; g_pendingUP.count = vertexCount;
  g_pendingUP.stride = stride; g_pendingUP.data = guestData; g_pendingUP.vs = probe.vs; g_pendingUP.ps = probe.ps;
  g_pendingUP.state.assign(state, state + kStateSize);
  ApplyMaterialConstants(device, g_pendingUP.state.data());
}

void RecordDrawUP(uint32_t device, uint32_t primitive, uint32_t vertexCount, const uint8_t* data, uint32_t stride) {
  FlushPendingUP();
  RecordDrawUPImpl(device, primitive, vertexCount, data, stride, nullptr);
}

namespace {
void RecordDrawUPImpl(uint32_t device, uint32_t primitive, uint32_t vertexCount, const uint8_t* data, uint32_t stride, const PendingUP* frozen) {
  const uint8_t* state = frozen ? frozen->state.data() : Virtual(device + kStateBegin, kStateSize);
  if (!state || !data || !stride || !vertexCount || vertexCount > 65535) return;
  Cmd c{Kind::Draw};
  c.up = true;
  if (frozen) { c.vs = frozen->vs; c.ps = frozen->ps; }
  else if (!PrepareShaders(c, device)) return;
  c.state = Append(g_building, state, kStateSize);
  if (!frozen) ApplyMaterialConstants(device, g_building.blob.data() + c.state);
  g_srcIndices.clear();
  for (uint32_t i = 0; i < vertexCount; ++i) g_srcIndices.push_back(i);
  if (!Triangulate(primitive, g_srcIndices, g_triIndices)) { RecordSkip("tipo de primitiva não suportado (UP)"); return; }
  if (g_triIndices.empty()) return;
  if (!SnapshotInputs(c, g_building.blob.data() + c.state, 0, vertexCount, data, stride)) return;
  TraceDraw(c, g_building.blob.data() + c.state, primitive, vertexCount, false);
  c.indexCount = uint32_t(g_triIndices.size());
  c.prim = uint8_t(primitive);
  c.mode = g_triMode;
  if (ReferenceBuffers() || c.up) c.indices = Append(g_building, g_triIndices.data(), g_triIndices.size() * 2);
  else {
    c.indexData = g_bufferSnapshots.Indices(c.indexAddress, g_triIndices.data(), c.indexCount, g_bufferRecordingFrame);
    g_building.bufferBytes += c.indexData->raw.size() + c.indexData->bytes.size();
  }
  g_building.cmds.push_back(std::move(c));
}

}  // namespace

void RecordResolve(uint32_t device, uint32_t flags, const int32_t* rect, uint32_t destTexture, uint32_t clearColorArgb, uint32_t level, float clearDepth) {
  FlushPendingUP();
  const uint8_t* state = Virtual(device + kStateBegin, kStateSize);
  if (!state) return;
  if ((flags & 4) && !destTexture && !(flags & 0x300)) return;  // D3DRESOLVE_DEPTHSTENCIL = 4 sem destino nem limpeza
  Cmd c{Kind::Resolve};
  c.flags = flags; c.argb = clearColorArgb; c.clearDepth = clearDepth; c.level = uint8_t(level < 16 ? level : 0);
  if (rect) { std::memcpy(c.rect, rect, sizeof c.rect); c.hasRect = true; }
  c.state = Append(g_building, state, kStateSize);
  if (destTexture) {
    // Textura D3D do 9328: fetch constant em +0x1C (o 20871 usa +0x18). Conferido no rastro de 07/11:
    // objeto+0x1C = 8A000002 (tipo textura), +0x24 = 0059E4FF (1280x720).
    if (const uint8_t* fetch = Virtual(destTexture + 0x1C, 24)) c.fetch = Append(g_building, fetch, 24);
    // Nível de mip > 0: o destino é o subrecurso daquele nível. A cópia do fetch passa a ter largura/altura do
    // nível, e a chave (endereço, largura, altura) separa o alvo do nível 0. Antes o nível 1/2 da cadeia de bloom
    // era gravado no canto da textura do nível 0 e aparecia como uma cópia da cena num quarto da tela.
    if (level > 0 && level < 13 && c.fetch != SIZE_MAX) {
      uint8_t* w = g_building.blob.data() + c.fetch + 8;
      uint32_t w2 = BE32(w), width = (w2 & 0x1FFF) + 1, height = ((w2 >> 13) & 0x1FFF) + 1;
      width = std::max(1u, width >> level); height = std::max(1u, height >> level);
      w2 = (w2 & ~0x3FFFFFFu) | (width - 1) | (height - 1) << 13;
      w[0] = uint8_t(w2 >> 24); w[1] = uint8_t(w2 >> 16); w[2] = uint8_t(w2 >> 8); w[3] = uint8_t(w2);
      static uint32_t logged = 0;
      if (logged++ < 4) std::fprintf(stderr, "[nier-gl] Resolve no nível de mip %u: destino %ux%u próprio\n", level, width, height);
    }
    if (TraceThisFrame()) {
      const uint8_t* obj = Virtual(destTexture, 0x40);
      if (obj) {
        std::fprintf(stderr, "[nier-trace] resolve flags %08X dest %08X objeto:", flags, destTexture);
        for (int i = 0; i < 16; ++i) std::fprintf(stderr, " %08X", BE32(obj + 4 * i));
        auto t = xenos::DecodeFetch(obj + 0x1C);
        std::fprintf(stderr, " -> fetch+0x1C base %08X %ux%u fmt %u\n", t.base, t.width, t.height, t.format);
      }
    }
  }
  g_building.cmds.push_back(std::move(c));
}

// ClearF(dev, flags, rect*, cor RGBA*, Z, stencil) do jogo: vira um comando de limpeza (mesmo caminho do Resolve com
// limpeza, sem destino). Bandeiras do XDK 360: 0xF = alvos de cor, 0x10 = Z, 0x20 = stencil (ignorado).
void RecordClear(uint32_t device, uint32_t flags, const int32_t* rect, uint32_t argb, float clearDepth) {
  uint32_t f = ((flags & 0xF) ? 0x100u : 0u) | ((flags & 0x10) ? 0x200u : 0u);  // stencil sozinho (0x20): o renderer não usa stencil
  static int logged = 0;
  if (logged < 400 && std::getenv("NIER_TRACE_CLEAR") && (argb & 0xFFFFFF)) { ++logged; std::fprintf(stderr, "[nier-clear] quadro %llu flags %08X cor %08X rect %s\n", (unsigned long long)g_frames.load(), flags, argb, rect ? "sim" : "não"); }
  if (!f) return;
  RecordResolve(device, f, rect, 0, argb, 0, clearDepth);
}
void RecordPresentInterval(uint32_t state) {
  // XDK 9328 maps render state 94 to the packet interval at 0x8257A7EC.
  switch (state) {
    case 0: case 1: g_interval = 1; break;
    case 2: g_interval = 2; break;
    case 4: g_interval = 3; break;
    default: g_interval = 0; break;
  }
}

void DriveTestInput(uint64_t frame);  // test_input.cpp

void Present() {
  if (!g_enabled) return;
  { thread_local bool once = (DrawThreadPriority(), true); (void)once; }
  FlushPendingUP();
  FinishPalettes();
  if (PalProbe() && g_presented.load() % 300 == 0)
    std::fprintf(stderr, "[nier-paleta] modo %d paletas %llu mudaram até o fim do quadro %llu, até o desenho %llu; neste quadro %zu (%zu KB)\n", PalSnapMode(), (unsigned long long)g_palTotal.exchange(0), (unsigned long long)g_palEnd.exchange(0), (unsigned long long)g_palReplay.exchange(0), g_building.pals.size(), [] { size_t b = 0; for (auto& x : g_building.pals) b += x.bytes; return b >> 10; }());
  static long long sceneDelay = std::getenv("NIER_RENDER_TRACE_SCENE") ? std::atoll(std::getenv("NIER_RENDER_TRACE_SCENE")) : -1;
  if (sceneDelay >= 0 && g_traceFrame.load() < 0 && g_building.cmds.size() > 60) {
    g_traceFrame = (long long)g_presented.load() + 1 + sceneDelay;
    std::fprintf(stderr, "[nier-trace] cena 3D no quadro %llu; rastro no quadro %lld\n", (unsigned long long)g_presented.load(), g_traceFrame.load());
  }
  ++g_bufferRecordingFrame;
  if (g_bufferRecordingFrame % 60 == 0) {
    std::erase_if(g_triCache, [](const auto& entry) { return g_bufferRecordingFrame - entry.second.used > 120; });
  }
  DriveTestInput(++g_presented);
  ++g_fsUpdates;
  static int fsMode = [] {  // 0 = auto
    const char* e = std::getenv("NIER_FRAMESKIP");
    if (!e) return -1;  // decide pelo GPU (g_frameskipAuto) quando a thread GL já iniciou
    if (!std::strcmp(e, "auto")) return 0;
    return std::clamp(std::atoi(e), 1, 4);
  }();
  int mode = fsMode >= 0 ? fsMode : (g_frameskipAuto.load() ? 0 : 1);
  static uint64_t burst = 0;
  auto noteDrop = [&] { ++g_fsDropped; if (++burst > g_fsMaxBurst.load()) g_fsMaxBurst = burst; };
  if (mode >= 2 && (g_presented.load() % uint64_t(mode)) != 0 && g_traceFrame.load() < 0) {
    g_building.Clear(); noteDrop();  // fixo: 1 desenhado a cada N, pulos espalhados; o jogo não espera
    return;
  }
  auto waitStart = Clock::now();
  static Clock::time_point previousSubmit{};
  auto recordQueueTimes = [&] {
    if (StallThreshold() <= 0) return;
    g_inflight.queuedAt = Clock::now();
    g_inflight.producerMs = previousSubmit == Clock::time_point{} ? 0 : Ms(previousSubmit, waitStart);
    g_inflight.queueWaitMs = Ms(waitStart, g_inflight.queuedAt);
    previousSubmit = g_inflight.queuedAt;
  };
  std::unique_lock lock(g_queueMutex);
  if (mode == 0 && g_hasQueuedFrame && !g_quit && burst < 3 && g_traceFrame.load() < 0) {
    // auto: a thread GL está ocupada; o quadro novo toma o lugar do que ainda não começou (esse é pulado)
    g_inflight.blob.swap(g_building.blob);
    g_inflight.pals.swap(g_building.pals);
    g_inflight.cmds.swap(g_building.cmds);
    g_inflight.skinJobs.swap(g_building.skinJobs);
    g_inflight.presentInterval = g_interval;
    recordQueueTimes();
    g_building.Clear();
    noteDrop();
    return;
  }
  static const bool allowAhead = std::getenv("NIER_RENDER_AHEAD") != nullptr;
  const bool canQueue = mode == 0 || allowAhead;
  g_queueCv.wait(lock, [canQueue] { return g_quit || (!g_hasQueuedFrame && (canQueue || !g_renderingFrame)); });
  if (g_quit) { g_building.Clear(); return; }
  burst = 0;
  g_gameWaitNs += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - waitStart).count());
  g_inflight.blob.swap(g_building.blob);
  g_inflight.pals.swap(g_building.pals);
  g_inflight.cmds.swap(g_building.cmds);
  g_inflight.skinJobs.swap(g_building.skinJobs);
  g_inflight.presentInterval = g_interval;
  recordQueueTimes();
  g_building.Clear();
  g_hasQueuedFrame = true;
  lock.unlock();
  g_queueCv.notify_all();
}

Stats ReadStats() {
  return {g_frames.load(), g_draws.load(), g_skipped.load(), g_recordedBytes.load(), g_lastFrameMs.load(), g_interval.load()};
}

}  // namespace nier::render
