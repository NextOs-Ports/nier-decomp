#include "../xenos_gamma_image.h"
#include "../xenos_texture.h"
// nxgl: GLES2 (subconjunto do renderizador do NieR) sobre Vulkan. Ver nxgl_vk.h.
#include "nxgl_vk.h"
#include "pipeline_cache_file.h"
#include "gpu_watchdog.h"
#include <csignal>
#include <unistd.h>
#include <thread>
#include <mutex>
#include <dirent.h>
#include <cstddef>
#include <string_view>
#include <condition_variable>
#include <optional>

#include "essl_vk.h"
#include "nxgl_display.h"

#include <vulkan/vulkan.h>
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include <glslang/Include/glslang_c_interface.h>  // glslang 11 (SDK ReXGlue), cabeçalho em vk/third_party

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <set>
#include <unordered_map>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

#define VKCHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "[nxgl] %s = %d (%s:%d)\n", #x, int(r_), __FILE__, __LINE__); } } while (0)

bool Env(const char* n) { const char* v = std::getenv(n); return v && *v && std::strcmp(v, "0") != 0; }

bool ShaderWorkerOn() {
  static const bool on = !std::getenv("NIER_SHADER_WORKER") || Env("NIER_SHADER_WORKER");
  return on;
}

class ShaderWorker {
  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<std::function<void()>> jobs_;
  bool stop_ = false;
  std::array<std::thread, 2> threads_;

  void Run() {
    for (;;) {
      std::function<void()> job;
      {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
        if (jobs_.empty()) return;
        job = std::move(jobs_.front());
        jobs_.pop_front();
      }
      job();
    }
  }

 public:
  ShaderWorker() {
    if (ShaderWorkerOn()) {
      try {
        for (auto& thread : threads_) thread = std::thread([this] { Run(); });
      } catch (const std::system_error&) {
        std::fprintf(stderr, "[nxgl] shader workers limitados\n");
      }
    }
  }

  template<class Work>
  auto Post(Work work) {
    auto task = std::make_shared<std::packaged_task<decltype(work())()>>(std::move(work));
    auto result = task->get_future();
    if (threads_[0].joinable()) {
      {
        std::lock_guard lock(mutex_);
        jobs_.emplace_back([task] { (*task)(); });
      }
      ready_.notify_one();
    } else {
      (*task)();
    }
    return result;
  }

  ~ShaderWorker() {
    {
      std::lock_guard lock(mutex_);
      stop_ = true;
    }
    ready_.notify_all();
    for (auto& thread : threads_)
      if (thread.joinable()) thread.join();
  }
};

ShaderWorker& ShaderJobs() {
  static ShaderWorker worker;
  return worker;
}

uint64_t Fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
  return h;
}

std::unordered_map<std::string, std::string> g_shaderOverrides;
bool g_shaderOverridesLoaded = false;

std::optional<std::string> ReadShaderOverride(const std::string& path) {
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return std::nullopt;
  std::string source;
  char chunk[4096];
  while (const size_t read = std::fread(chunk, 1, sizeof chunk, file)) source.append(chunk, read);
  std::fclose(file);
  return source;
}

void LoadShaderOverrides() {
  const char* path = std::getenv("NXGL_SHADER_OVERRIDE");
  if (!path || !ShaderWorkerOn()) return;
  DIR* dir = opendir(*path ? path : "/");
  if (!dir) return;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name.size() != 26 || (name.compare(16, 10, ".main.vert") && name.compare(16, 10, ".main.frag")))
      continue;
    if (auto source = ReadShaderOverride(std::string(path) + "/" + name))
      g_shaderOverrides.emplace(name, std::move(*source));
  }
  closedir(dir);
  g_shaderOverridesLoaded = true;
}

// ------------------------------------------------------------------------------------------------ dispositivo
struct Device {
  VkInstance inst = VK_NULL_HANDLE;
  VkPhysicalDevice phys = VK_NULL_HANDLE;
  VkDevice dev = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  uint32_t qfam = 0;
  VmaAllocator vma = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties props{};
  VkPipelineCache pcache = VK_NULL_HANDLE;
  VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
  VkImageAspectFlags depthAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  bool ready = false;
  std::string name;
} V;

nxgl::Stats g_stats;
double g_pipelineCreateMs = 0;
uint64_t g_queueSubmits = 0;
bool g_pipeStatsOn = false;  // NXGL_PIPESTATS=1 (PC): invocações de PS por desenho, somadas por programa
struct ProgStat { double frag = 0, vert = 0, draws = 0; };
std::map<uint32_t, ProgStat> g_progStats; uint64_t g_progStatFrames = 0;
bool GpuProfile() { static bool on = std::getenv("NXGL_GPU_PROFILE") != nullptr; return on; }
constexpr uint32_t kMaxQueries = 1024;
struct ProfAcc { double ms = 0; uint64_t n = 0; uint32_t w = 0, h = 0, draws = 0, prog = 0; bool cc = false, cd = false, d = false; };
std::vector<ProfAcc> g_prof; double g_profFrameMs = 0; uint64_t g_profFrames = 0;

// ------------------------------------------------------------------------------------------------ anéis por quadro
struct Ring {
  VkBuffer buf = VK_NULL_HANDLE;
  VmaAllocation alloc = VK_NULL_HANDLE;
  uint8_t* map = nullptr;
  VkDeviceSize size = 0, head = 0;
};

constexpr int kSlots = 3;
struct Slot {
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer pre = VK_NULL_HANDLE, main = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  bool pending = false;   // submetido e ainda não esperado
  Ring stream, uniform;
  VkDescriptorPool dpool = VK_NULL_HANDLE;
  VkDescriptorSet uboSet = VK_NULL_HANDLE;
  std::vector<std::function<void()>> deletions;
  std::vector<std::pair<VkBuffer, VmaAllocation>> overflow;
  std::unordered_map<uint64_t, VkDescriptorSet> setCache;
  VkQueryPool stats = VK_NULL_HANDLE; uint32_t statCount = 0; std::vector<uint32_t> statProg;  // NXGL_PIPESTATS
  VkQueryPool queries = VK_NULL_HANDLE;   // NXGL_GPU_PROFILE: carimbo de tempo no fim de cada passe
  VkQueryPool occ = VK_NULL_HANDLE; uint32_t occCount = 0; std::vector<int16_t> occTag;  // cobertura por etiqueta (SetCoverageTag)
  struct PreKey { uint64_t key; uint32_t draws; uint32_t indices; float ratio; };
  std::vector<PreKey> preKeys;  // etiquetas >= 16: sonda do pré-passe (16 + 2*i + tipo; 0 = sobreviventes, 1 = visíveis)
  struct PassInfo { uint32_t w, h, draws; bool clearColor, clearDepth, depth; uint32_t query; uint32_t prog; };
  std::vector<PassInfo> passInfo;
  uint32_t queryCount = 0;
  struct Readback { const uint8_t* ptr; std::function<void(const uint8_t*)> done; };
  std::vector<Readback> readbacks;  // entregues quando a cerca do quadro passar
};
Slot g_slots[kSlots];
int g_cur = 0;
uint64_t g_batch = 1;        // sobe a cada submissão (inclusive as do meio do quadro: readback/finish)
bool g_recording = false;
int16_t g_covTag = -1;                 // etiqueta de cobertura dos desenhos gravados agora (-1 = sem consulta)
bool g_occPrecise = false;
constexpr uint32_t kMaxOcc = 1024;
constexpr int kOccBase = 1000;  // etiquetas de caixa (SetOcclusionId) ficam acima das de cobertura e das sondas
std::vector<std::pair<int, bool>> g_occResults;
// Decisão do pré-passe por desenho (programa + nº de índices): sonda 1 quadro em 16 mede sobreviventes do recorte na
// ordem do desenho (S) e visíveis (V). Saldo em pixels de PS inteiro = S*(1 - razão) - V - índices*kv.
struct PreStat { bool on = false; int64_t s = 0, v = 0; uint8_t stable = 0; };  // stable: sondas seguidas sem mudar a decisão
std::unordered_map<uint64_t, PreStat> g_pre;
int64_t g_coverage[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
bool g_preUsed = false;

Slot& Cur() { return g_slots[g_cur]; }

void CreateRing(Ring& r, VkDeviceSize size, VkBufferUsageFlags usage) {
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = size; bi.usage = usage;
  VmaAllocationCreateInfo ai{};
  ai.usage = VMA_MEMORY_USAGE_AUTO;
  ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  VmaAllocationInfo info{};
  VKCHECK(vmaCreateBuffer(V.vma, &bi, &ai, &r.buf, &r.alloc, &info));
  r.map = static_cast<uint8_t*>(info.pMappedData);
  r.size = size; r.head = 0;
}

// Aloca do anel do quadro; se não couber, buffer próprio que morre com o quadro.
struct RingAlloc { VkBuffer buf; VkDeviceSize off; uint8_t* ptr; };
RingAlloc AllocFrom(Ring& r, VkDeviceSize size, VkDeviceSize align, VkBufferUsageFlags usage) {
  VkDeviceSize at = (r.head + align - 1) & ~(align - 1);
  if (at + size <= r.size) { r.head = at + size; return {r.buf, at, r.map + at}; }
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = std::max<VkDeviceSize>(size, 64 * 1024); bi.usage = usage;
  VmaAllocationCreateInfo ai{};
  ai.usage = VMA_MEMORY_USAGE_AUTO;
  ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  VmaAllocationInfo info{};
  VkBuffer b; VmaAllocation a;
  VKCHECK(vmaCreateBuffer(V.vma, &bi, &ai, &b, &a, &info));
  Cur().overflow.push_back({b, a});
  static int warned = 0;
  if (warned++ < 4) std::fprintf(stderr, "[nxgl] anel cheio (%llu de %llu): buffer extra de %llu bytes\n", (unsigned long long)r.head, (unsigned long long)r.size, (unsigned long long)size);
  return {b, 0, static_cast<uint8_t*>(info.pMappedData)};
}
constexpr VkBufferUsageFlags kStreamUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
RingAlloc StreamAlloc(VkDeviceSize size, VkDeviceSize align = 16) { return AllocFrom(Cur().stream, size, align, kStreamUsage); }

// ------------------------------------------------------------------------------------------------ objetos GL
struct GBuf {
  VkBuffer vk = VK_NULL_HANDLE;
  VkDeviceSize off = 0;
  uint8_t* ptr = nullptr;
  size_t size = 0;
  VmaAllocation own = VK_NULL_HANDLE;   // buffer próprio (STATIC); nulo = pedaço do anel
  uint64_t ringBatchFrame = 0;          // quadro (g_frameSerial) em que o pedaço do anel foi alocado
  uint64_t useBatch = 0;                // última submissão que leu este buffer
};

struct GTex {
  uint32_t w = 0, h = 0, levels = 1;
  VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
  GLenum glFormat = GL_RGBA;
  bool depth = false, renderbuffer = false;
  VkComponentMapping swz{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
  VkImage img = VK_NULL_HANDLE;
  VmaAllocation alloc = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;           // amostragem (todos os níveis, swizzle)
  std::vector<VkImageView> levelViews;         // anexo por nível (sem swizzle)
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  GLint minF = GL_NEAREST_MIPMAP_LINEAR, magF = GL_LINEAR, wrapS = GL_REPEAT, wrapT = GL_REPEAT;
  bool wantMips = false;
  bool transfer = true;                        // imagem criada com uso de cópia (alvos de render nascem sem: AFBC)
  bool needTransfer = false;                   // alvo que já precisou de cópia: recria com o uso
  bool hasContent = false;                     // algo foi escrito (upload/desenho/limpeza)
  bool discarded = false;                      // conteúdo indefinido (DiscardFramebuffer): próximo passe não carrega
  std::vector<std::vector<uint8_t>> pending;   // níveis enviados antes da imagem existir
  std::vector<std::pair<uint32_t, uint32_t>> pendingDims;
  uint64_t useBatch = 0;                       // última submissão que tocou na imagem
  uint64_t version = 1;                        // sobe quando o conteúdo muda (cópia decodificada da gama refaz)
  std::vector<uint64_t> fbKeys;                // framebuffers Vulkan que usam esta imagem
};

struct GFbo { GLuint color = 0; GLint colorLevel = 0; GLuint depth = 0; bool depthRb = false; };

struct GShader {
  GLenum type = 0;
  std::string src;
  std::shared_future<nier::render::vk::Converted> prepared;
};

struct UniformRef { uint8_t stage; uint32_t offset; uint32_t count; uint32_t comps; bool isInt; };
struct LocEntry { std::string name; std::vector<UniformRef> refs; int samplerIdx = -1; uint32_t arraySize = 1; GLenum type = GL_FLOAT_VEC4; };
struct SamplerBinding { uint32_t binding; int unit = 0; };
struct StageCode {
  uint64_t file = 0, content = 0;
  bool operator==(const StageCode& b) const { return file == b.file && content == b.content; }
};
struct GProg {
  // File keys locate SPIR-V. Content keys also distinguish offline replacements.
  StageCode code[4]{}; // vertex, fragment, depth prepass, fragment without discard
  uint64_t samplerMask = 0;
  GLuint vs = 0, fs = 0;
  std::map<std::string, GLuint> bindAttr;
  bool linked = false;
  std::string log;
  VkShaderModule mods[2]{};
  VkDescriptorSetLayout texLayout = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::vector<uint8_t> ubo[2];
  bool dirty[2] = {true, true};
  VkDeviceSize lastOff[2] = {0, 0};
  uint64_t lastOffFrame = 0;
  std::vector<LocEntry> locs;
  std::vector<SamplerBinding> samplers;
  uint32_t inputMask = 0;
  uint32_t id = 0;
  uint8_t alphaFunc = 8;  // último valor do uniforme alphaFunc (constante de especialização do PS; 8 = desconhecido)
  // Pré-passe de profundidade por desenho (PS caro com discard): modPre = PS cortado logo depois do último discard
  // (só decide o recorte), modNoKill = PS inteiro sem discard (roda com Z IGUAL, só nos pixels visíveis).
  VkShaderModule modPre = VK_NULL_HANDLE, modNoKill = VK_NULL_HANDLE;
  bool alphaBlock = false;
  float preRatio = 1;  // custo do PS do recorte / PS inteiro (por linhas do corpo)
};

// Objeto por nome GL com índice direto: os nomes crescem de um em um e a busca no hash custava 5 % da thread de replay
// (lista ligada fora do cache). Os nós continuam no unordered_map (endereço estável); nome fora da faixa cai nele.
template <class T> class NameMap {
 public:
  using value_type = std::pair<const GLuint, T>;
  struct It { value_type* p; value_type* operator->() const { return p; } value_type& operator*() const { return *p; } bool operator==(const It& o) const { return p == o.p; } };
  T& operator[](GLuint id) { if (value_type* v = Direct(id)) return v->second; auto it = map_.try_emplace(id).first; Put(id, &*it); return it->second; }
  T& at(GLuint id) { if (value_type* v = Direct(id)) return v->second; return map_.at(id); }
  It find(GLuint id) { if (value_type* v = Direct(id)) return {v}; if (id < kDirect) return {nullptr}; auto it = map_.find(id); return {it == map_.end() ? nullptr : &*it}; }
  It end() { return {nullptr}; }
  void erase(GLuint id) { if (id < index_.size()) index_[id] = nullptr; map_.erase(id); }
  void erase(It it) { erase(GLuint(it->first)); }
 private:
  static constexpr GLuint kDirect = 1u << 20;
  value_type* Direct(GLuint id) const { return id < index_.size() ? index_[id] : nullptr; }
  void Put(GLuint id, value_type* v) { if (id >= kDirect) return; if (id >= index_.size()) index_.resize(std::max<size_t>(size_t(id) + 1, index_.size() * 2 + 1024)); index_[id] = v; }
  std::unordered_map<GLuint, T> map_;
  std::vector<value_type*> index_;
};
NameMap<GBuf> g_bufs;
NameMap<GTex> g_texs;
NameMap<GFbo> g_fbos;
NameMap<GShader> g_shaders;
NameMap<GProg> g_progs;
GLuint g_nextName = 1;
constexpr GLuint kBackbuffer = 0xFFFF0000u;
uint64_t g_frameSerial = 1;
uint32_t g_passInFrame = 0;  // índice do passe no quadro (perfil/medida)
GLuint g_directPresent = 0;  // textura mostrada direto no buffer de tela (sem o passe de apresentação)

// ------------------------------------------------------------------------------------------------ estado GL
struct Attrib { bool enabled = false; GLint size = 4; GLenum type = GL_FLOAT; bool norm = false; GLsizei stride = 0; GLuint buffer = 0; uintptr_t offset = 0; };
struct State {
  GLuint arrayBuffer = 0, elementBuffer = 0, fbo = 0, renderbuffer = 0, program = 0;
  int unit = 0;
  GLuint tex[32] = {};
  Attrib attribs[16];
  bool blend = false, depthTest = false, cull = false, scissorTest = false;
  GLenum srcRGB = GL_ONE, dstRGB = GL_ZERO, srcA = GL_ONE, dstA = GL_ZERO, eqRGB = GL_FUNC_ADD, eqA = GL_FUNC_ADD;
  uint8_t colorMask = 0xF;
  bool depthMask = true;
  GLenum depthFunc = GL_LESS, cullFace = GL_BACK, frontFace = GL_CCW;
  float depthN = 0, depthF = 1;
  GLint vp[4] = {0, 0, 1280, 720}, sc[4] = {0, 0, 1280, 720};
  float clearColor[4] = {0, 0, 0, 0}, clearDepth = 1;
  GLint unpackAlign = 4, packAlign = 4;
} S;

// ------------------------------------------------------------------------------------------------ passes
struct PipeKey {
  uint32_t prog;
  uint8_t topo, blend, colorMask, depthTest, depthWrite, depthFunc, cull, front;
  uint8_t srcRGB, dstRGB, srcA, dstA, eqRGB, eqA, nattr, pad;
  VkFormat color, depth;
  struct { uint8_t loc; uint8_t dummy; uint16_t stride; VkFormat fmt; } attr[16];
};
struct GProg;
struct DrawOp {
  PipeKey key; GProg* prog;  // pipeline resolvido ao fechar o passe (anexos finais conhecidos)
  VkPipeline pipe; VkPipelineLayout layout; VkDescriptorSet texSet;
  uint32_t uboOff[2];
  uint32_t nvb; VkBuffer vb[16]; VkDeviceSize vbo[16];
  VkBuffer ib; VkDeviceSize ibo; VkIndexType itype;
  uint32_t count, first; bool indexed;
  int16_t covTag;
  VkViewport vp; VkRect2D sc;
};
struct ClearOp { VkClearAttachment att[2]; uint32_t n; VkClearRect rect; };
struct Op { bool draw; DrawOp d; ClearOp c; };
struct Pass {
  bool open = false;
  GLuint colorTex = 0, depthTex = 0; uint32_t colorLevel = 0;
  uint32_t w = 0, h = 0;
  VkAttachmentLoadOp colorLoad = VK_ATTACHMENT_LOAD_OP_LOAD, depthLoad = VK_ATTACHMENT_LOAD_OP_LOAD;
  VkClearValue cc{}, dc{};
  bool depthDiscard = false;
  bool colorGeneral = false, depthGeneral = false;  // anexo também amostrado no passe (realimentação): layout GENERAL
  std::vector<Op> ops;
  std::vector<GLuint> sampled;
} P;

// caches
std::unordered_map<uint64_t, VkRenderPass> g_renderPasses;
std::unordered_map<uint64_t, VkFramebuffer> g_framebuffers;
std::string_view PipelineBytes(const PipeKey& key) {
  const size_t used = offsetof(PipeKey, attr) + key.nattr * sizeof(key.attr[0]);
  return {reinterpret_cast<const char*>(&key), used};
}
struct PipelineHash {
  size_t operator()(const PipeKey& key) const { return std::hash<std::string_view>{}(PipelineBytes(key)); }
};
struct PipelineEqual {
  bool operator()(const PipeKey& a, const PipeKey& b) const { return PipelineBytes(a) == PipelineBytes(b); }
};
std::unordered_map<PipeKey, VkPipeline, PipelineHash, PipelineEqual> g_pipelines;
std::unordered_map<uint64_t, VkDescriptorSetLayout> g_texLayouts;
std::unordered_map<uint64_t, VkSampler> g_samplers;
VkDescriptorSetLayout g_uboLayout = VK_NULL_HANDLE;
VkBuffer g_dummyVb = VK_NULL_HANDLE; VmaAllocation g_dummyAlloc = VK_NULL_HANDLE;
GLuint g_whiteTex = 0;

// ------------------------------------------------------------------------------------------------ comandos
void BeginRecording() {
  if (g_recording) return;
  Slot& s = Cur();
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  VKCHECK(vkBeginCommandBuffer(s.pre, &bi));
  VKCHECK(vkBeginCommandBuffer(s.main, &bi));
  if (s.stats && s.statCount == 0) vkCmdResetQueryPool(s.main, s.stats, 0, 4096);
  if (s.occ && s.occCount == 0) vkCmdResetQueryPool(s.main, s.occ, 0, kMaxOcc);
  if (GpuProfile() && s.queries && s.queryCount == 0) {
    vkCmdResetQueryPool(s.main, s.queries, 0, kMaxQueries);
    vkCmdWriteTimestamp(s.main, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s.queries, 0);
    s.queryCount = 1;
  }
  g_recording = true;
  g_preUsed = false;
}

// Estágios/acessos por disposição. Numa GPU tiler a barreira não pode esperar o estágio de vértices à toa: o passe
// seguinte já roda os vértices enquanto o anterior termina os pixels (o driver GLES faz isso sozinho).
void LayoutUse(VkImageLayout l, bool src, VkPipelineStageFlags& stage, VkAccessFlags& access) {
  switch (l) {
    case VK_IMAGE_LAYOUT_UNDEFINED: stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; access = 0; break;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
      stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      access = src ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT); break;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
      stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
      access = src ? VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : (VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT); break;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
      stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; access = src ? 0 : VK_ACCESS_SHADER_READ_BIT; break;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: stage = VK_PIPELINE_STAGE_TRANSFER_BIT; access = src ? 0 : VK_ACCESS_TRANSFER_READ_BIT; break;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: stage = VK_PIPELINE_STAGE_TRANSFER_BIT; access = VK_ACCESS_TRANSFER_WRITE_BIT; break;
    default:  // GENERAL (realimentação)
      stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | (src ? 0 : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
  }
}

void Barrier(VkCommandBuffer cb, GTex& t, VkImageLayout to) {
  static const bool wide = Env("NXGL_WIDE_BARRIERS");  // A/B: barreira larga antiga (todos os estágios)
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  VkPipelineStageFlags srcStage, dstStage;
  LayoutUse(t.layout, true, srcStage, b.srcAccessMask);
  LayoutUse(to, false, dstStage, b.dstAccessMask);
  if (t.layout == to && to == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return;  // leitura -> leitura: nada a ordenar
  if (wide) {
    srcStage = dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  }
  b.oldLayout = t.layout;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = t.img;
  b.subresourceRange = {t.depth ? V.depthAspect : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, t.levels, 0, 1};
  vkCmdPipelineBarrier(cb, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
  t.layout = to;
}

VkFormat PickDepthFormat() {
  const VkFormat order[] = {VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM};
  for (VkFormat f : order) {
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(V.phys, f, &fp);
    auto need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & need) == need) return f;
  }
  return VK_FORMAT_D16_UNORM;
}

void DestroyTexImage(GTex& t) {
  if (!t.img) return;
  VkImage img = t.img; VmaAllocation a = t.alloc; VkImageView v = t.view; auto lv = std::move(t.levelViews);
  std::vector<VkFramebuffer> retired;
  for (uint64_t key : t.fbKeys) {
    auto node = g_framebuffers.extract(key);
    if (!node.empty()) retired.push_back(node.mapped());
  }
  t.fbKeys.clear();
  Cur().deletions.push_back([img, a, v, lv = std::move(lv), retired = std::move(retired)] {
    for (VkFramebuffer fb : retired) vkDestroyFramebuffer(V.dev, fb, nullptr);
    for (VkImageView x : lv) if (x) vkDestroyImageView(V.dev, x, nullptr);
    if (v) vkDestroyImageView(V.dev, v, nullptr);
    vmaDestroyImage(V.vma, img, a);
  });
  t.img = VK_NULL_HANDLE; t.alloc = VK_NULL_HANDLE; t.view = VK_NULL_HANDLE; t.levelViews.clear();
  t.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

uint32_t BytesPerTexel(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM: return 8;
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_R16_UNORM: return 2;
    default: return 4;
  }
}

void FlushPass();

// Cria a imagem Vulkan da textura (e envia os níveis pendentes) no primeiro uso.
void Realize(GTex& t) {
  if (t.img || !t.w || !t.h) return;
  uint32_t maxLevels = 1; for (uint32_t m = std::max(t.w, t.h); m > 1; m >>= 1) ++maxLevels;
  t.levels = t.wantMips ? maxLevels : std::max<uint32_t>(1, uint32_t(t.pending.size()));
  t.levels = std::min(t.levels, maxLevels);
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType = VK_IMAGE_TYPE_2D; ci.format = t.fmt; ci.extent = {t.w, t.h, 1};
  ci.mipLevels = t.levels; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  // Alvo de render (sem dados enviados) nasce só com amostragem + anexo: o uso de cópia pode tirar a compressão AFBC
  // da Mali. Quem precisar de cópia depois (leitura da exposição, cópia de tela) é recriado com o uso (EnsureTransfer).
  static const bool rtTransfer = Env("NXGL_RT_TRANSFER");
  const bool rt = t.pending.empty() || t.pending[0].empty();
  t.transfer = !rt || t.needTransfer || rtTransfer;
  ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (t.transfer ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0) |
             (t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
  VKCHECK(vmaCreateImage(V.vma, &ci, &ai, &t.img, &t.alloc, nullptr));
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = t.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = t.fmt; vi.components = t.swz;
  vi.subresourceRange = {t.depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, t.levels, 0, 1};
  VKCHECK(vkCreateImageView(V.dev, &vi, nullptr, &t.view));
  t.levelViews.assign(t.levels, VK_NULL_HANDLE);
  t.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (t.pending.empty() || t.pending[0].empty()) { t.pending.clear(); t.pendingDims.clear(); return; }
  // envio dos níveis pendentes (antes do quadro, se a textura ainda não foi usada nesta submissão)
  BeginRecording();
  VkCommandBuffer cb = Cur().pre; g_preUsed = true;
  Barrier(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  for (uint32_t l = 0; l < t.pending.size() && l < t.levels; ++l) {
    if (t.pending[l].empty()) continue;
    auto [lw, lh] = t.pendingDims[l];
    auto st = StreamAlloc(t.pending[l].size(), 16);
    std::memcpy(st.ptr, t.pending[l].data(), t.pending[l].size());
    g_stats.uploadBytes += t.pending[l].size();
    VkBufferImageCopy r{};
    r.bufferOffset = st.off;
    r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
    r.imageExtent = {lw, lh, 1};
    vkCmdCopyBufferToImage(cb, st.buf, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
  }
  if (t.wantMips && t.levels > 1 && t.pending.size() <= 1) {
    for (uint32_t l = 1; l < t.levels; ++l) {
      VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = t.img;
      b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 1, 0, 1};
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
      VkImageBlit bl{};
      bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
      bl.srcOffsets[1] = {int32_t(std::max(1u, t.w >> (l - 1))), int32_t(std::max(1u, t.h >> (l - 1))), 1};
      bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
      bl.dstOffsets[1] = {int32_t(std::max(1u, t.w >> l)), int32_t(std::max(1u, t.h >> l)), 1};
      vkCmdBlitImage(cb, t.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    }
    // níveis 0..n-2 estão em SRC, o último em DST: unifica para leitura
    VkImageMemoryBarrier b[2]{};
    for (auto& x : b) { x.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER; x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; x.image = t.img; x.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; x.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; }
    b[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, t.levels - 1, 0, 1};
    b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, t.levels - 1, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    t.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  }
  t.hasContent = true; ++t.version;
  t.pending.clear(); t.pendingDims.clear();
}

// Alvo sem uso de cópia que precisa de cópia: recria a imagem com o uso (o conteúdo desse quadro se perde, 1 vez).
bool TexInOpenPass(GLuint id);
void EnsureTransfer(GLuint id, GTex& t) {
  if (!t.img || t.transfer) return;
  if (TexInOpenPass(id)) FlushPass();
  t.needTransfer = true;
  DestroyTexImage(t);
  t.hasContent = false;
  Realize(t);
  static int n = 0; if (n++ < 8) std::fprintf(stderr, "[nxgl] alvo %u %ux%u recriado com uso de cópia\n", id, t.w, t.h);
}

bool TexInOpenPass(GLuint id) {
  if (!P.open) return false;
  if (P.colorTex == id || P.depthTex == id) return true;
  return std::find(P.sampled.begin(), P.sampled.end(), id) != P.sampled.end();
}

// Conversão GL -> formato Vulkan + bytes por linha (alinhamento de unpack).
bool ConvertUpload(GLenum format, GLenum type, uint32_t w, uint32_t h, const void* px, VkFormat& vf, VkComponentMapping& swz, std::vector<uint8_t>& out) {
  swz = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
  uint32_t srcBpp = 4;
  if (format == GL_RGBA && type == GL_UNSIGNED_BYTE) { vf = VK_FORMAT_R8G8B8A8_UNORM; srcBpp = 4; }
  else if (format == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5) { vf = VK_FORMAT_R5G6B5_UNORM_PACK16; srcBpp = 2; }
  else if (format == GL_RGB && type == GL_UNSIGNED_BYTE) { vf = VK_FORMAT_R8G8B8A8_UNORM; srcBpp = 3; }
  else if (format == GL_LUMINANCE && type == GL_UNSIGNED_SHORT) { vf = VK_FORMAT_R16_UNORM; srcBpp = 2; swz = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ONE}; }  // tabelas 1D de 16 bits
  else if (format == GL_LUMINANCE) { vf = VK_FORMAT_R8_UNORM; srcBpp = 1; swz = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ONE}; }
  else if (format == GL_RG_EXT && type == GL_UNSIGNED_BYTE) { vf = VK_FORMAT_R8G8_UNORM; srcBpp = 2; }
  else if (format == GL_LUMINANCE_ALPHA) { vf = VK_FORMAT_R8G8_UNORM; srcBpp = 2; swz = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G}; }
  else if (format == GL_ALPHA) { vf = VK_FORMAT_R8_UNORM; srcBpp = 1; swz = {VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R}; }
  else { std::fprintf(stderr, "[nxgl] formato de textura sem suporte 0x%x/0x%x\n", format, type); return false; }
  if (!px) { out.clear(); return true; }
  uint32_t dstBpp = BytesPerTexel(vf);
  uint32_t row = w * srcBpp, pitch = (row + uint32_t(S.unpackAlign) - 1) / uint32_t(S.unpackAlign) * uint32_t(S.unpackAlign);
  out.resize(size_t(w) * h * dstBpp);
  const uint8_t* src = static_cast<const uint8_t*>(px);
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* s = src + size_t(y) * pitch;
    uint8_t* d = out.data() + size_t(y) * w * dstBpp;
    if (srcBpp == 3) for (uint32_t x = 0; x < w; ++x) { d[x * 4] = s[x * 3]; d[x * 4 + 1] = s[x * 3 + 1]; d[x * 4 + 2] = s[x * 3 + 2]; d[x * 4 + 3] = 255; }
    else std::memcpy(d, s, row);
  }
  return true;
}

void UploadLevel(GTex& t, GLuint id, uint32_t level, int32_t x, int32_t y, uint32_t w, uint32_t h, const std::vector<uint8_t>& data) {
  EnsureTransfer(id, t);
  // textura ainda não tocada nesta submissão e fora do passe aberto: envio no buffer "pre" (sem quebrar passe)
  bool inline_ = t.useBatch == g_batch || TexInOpenPass(id);
  if (TexInOpenPass(id)) FlushPass();
  BeginRecording();
  VkCommandBuffer cb = inline_ ? Cur().main : Cur().pre;
  if (!inline_) g_preUsed = true;
  Barrier(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  auto st = StreamAlloc(data.size(), 16);
  std::memcpy(st.ptr, data.data(), data.size());
  g_stats.uploadBytes += data.size();
  VkBufferImageCopy r{};
  r.bufferOffset = st.off;
  r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
  r.imageOffset = {x, y, 0};
  r.imageExtent = {w, h, 1};
  vkCmdCopyBufferToImage(cb, st.buf, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
  t.hasContent = true; ++t.version;
  if (inline_) t.useBatch = g_batch;
}

GTex* BoundTex() { auto it = g_texs.find(S.tex[S.unit]); return it == g_texs.end() ? nullptr : &it->second; }

// ------------------------------------------------------------------------------------------------ render pass / framebuffer
VkRenderPass GetRenderPass(VkFormat color, VkFormat depth, VkAttachmentLoadOp cl, VkAttachmentLoadOp dl, VkAttachmentStoreOp ds, bool cg = false, bool dg = false) {
  uint64_t key = Fnv(&color, sizeof color); key = Fnv(&depth, sizeof depth, key); key = Fnv(&cl, sizeof cl, key); key = Fnv(&dl, sizeof dl, key); key = Fnv(&ds, sizeof ds, key);
  key = Fnv(&cg, 1, key); key = Fnv(&dg, 1, key);
  const VkImageLayout cLay = cg ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkImageLayout dLay = dg ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  auto it = g_renderPasses.find(key);
  if (it != g_renderPasses.end()) return it->second;
  VkAttachmentDescription a[2]{};
  uint32_t n = 0;
  VkAttachmentReference cref{0, cLay}, dref{0, dLay};
  if (color != VK_FORMAT_UNDEFINED) {
    a[n].format = color; a[n].samples = VK_SAMPLE_COUNT_1_BIT; a[n].loadOp = cl; a[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[n].initialLayout = cl == VK_ATTACHMENT_LOAD_OP_LOAD ? cLay : VK_IMAGE_LAYOUT_UNDEFINED;
    a[n].finalLayout = cLay;
    cref.attachment = n++;
  }
  if (depth != VK_FORMAT_UNDEFINED) {
    a[n].format = depth; a[n].samples = VK_SAMPLE_COUNT_1_BIT; a[n].loadOp = dl; a[n].storeOp = ds;
    a[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[n].initialLayout = dl == VK_ATTACHMENT_LOAD_OP_LOAD ? dLay : VK_IMAGE_LAYOUT_UNDEFINED;
    a[n].finalLayout = dLay;
    dref.attachment = n++;
  }
  VkSubpassDescription sp{};
  sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sp.colorAttachmentCount = color != VK_FORMAT_UNDEFINED ? 1 : 0;
  sp.pColorAttachments = &cref;
  sp.pDepthStencilAttachment = depth != VK_FORMAT_UNDEFINED ? &dref : nullptr;
  VkSubpassDependency dep[2]{};
  VkPipelineStageFlags all = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  VkAccessFlags acc = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  dep[0].srcSubpass = VK_SUBPASS_EXTERNAL; dep[0].dstSubpass = 0;
  dep[0].srcStageMask = all | VK_PIPELINE_STAGE_TRANSFER_BIT; dep[0].dstStageMask = all;
  dep[0].srcAccessMask = acc | VK_ACCESS_TRANSFER_WRITE_BIT; dep[0].dstAccessMask = acc | VK_ACCESS_SHADER_READ_BIT;
  dep[1].srcSubpass = 0; dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  dep[1].srcStageMask = all; dep[1].dstStageMask = all | VK_PIPELINE_STAGE_TRANSFER_BIT;
  dep[1].srcAccessMask = acc; dep[1].dstAccessMask = acc | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  ci.attachmentCount = n; ci.pAttachments = a; ci.subpassCount = 1; ci.pSubpasses = &sp; ci.dependencyCount = 2; ci.pDependencies = dep;
  VkRenderPass rp; VKCHECK(vkCreateRenderPass(V.dev, &ci, nullptr, &rp));
  g_renderPasses[key] = rp;
  return rp;
}

VkImageView LevelView(GTex& t, uint32_t level) {
  if (level >= t.levelViews.size()) return VK_NULL_HANDLE;
  if (!t.levelViews[level]) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = t.fmt;
    vi.subresourceRange = {t.depth ? V.depthAspect : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), level, 1, 0, 1};
    VKCHECK(vkCreateImageView(V.dev, &vi, nullptr, &t.levelViews[level]));
  }
  return t.levelViews[level];
}

// ------------------------------------------------------------------------------------------------ pipelines
VkPipelineLayout g_currentLayout = VK_NULL_HANDLE;

VkBlendFactor BF(GLenum f) {
  switch (f) {
    case GL_ZERO: return VK_BLEND_FACTOR_ZERO; case GL_ONE: return VK_BLEND_FACTOR_ONE;
    case GL_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR; case GL_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR; case GL_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA; case GL_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA; case GL_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case GL_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR; case GL_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case GL_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA; case GL_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    case GL_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
  }
  return VK_BLEND_FACTOR_ONE;
}
VkBlendOp BO(GLenum e) { return e == GL_FUNC_SUBTRACT ? VK_BLEND_OP_SUBTRACT : e == GL_FUNC_REVERSE_SUBTRACT ? VK_BLEND_OP_REVERSE_SUBTRACT : VK_BLEND_OP_ADD; }

VkFormat AttribFormat(const Attrib& a) {
  int n = std::clamp(a.size, 1, 4);
  switch (a.type) {
    case GL_FLOAT: { const VkFormat f[] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}; return f[n - 1]; }
    case GL_HALF_FLOAT_OES: { const VkFormat f[] = {VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT}; return f[n - 1]; }
    case GL_BYTE: { const VkFormat fn[] = {VK_FORMAT_R8_SNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM};
                    const VkFormat fs[] = {VK_FORMAT_R8_SSCALED, VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R8G8B8A8_SSCALED}; return a.norm ? fn[n - 1] : fs[n - 1]; }
    case GL_UNSIGNED_BYTE: { const VkFormat fn[] = {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
                             const VkFormat fs[] = {VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8A8_USCALED}; return a.norm ? fn[n - 1] : fs[n - 1]; }
    case GL_SHORT: { const VkFormat fn[] = {VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM};
                     const VkFormat fs[] = {VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED}; return a.norm ? fn[n - 1] : fs[n - 1]; }
    case GL_UNSIGNED_SHORT: { const VkFormat fn[] = {VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM};
                              const VkFormat fs[] = {VK_FORMAT_R16_USCALED, VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16A16_USCALED}; return a.norm ? fn[n - 1] : fs[n - 1]; }
  }
  return VK_FORMAT_R32G32B32A32_SFLOAT;
}
uint32_t AttribBytes(const Attrib& a) {
  uint32_t c = uint32_t(std::clamp(a.size, 1, 4));
  switch (a.type) { case GL_BYTE: case GL_UNSIGNED_BYTE: return c; case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT_OES: return 2 * c; }
  return 4 * c;
}



VkPipeline CreatePipeline(const GProg& p, const PipeKey& key) {
  VkPipelineShaderStageCreateInfo st[2]{};
  for (int s = 0; s < 2; ++s) {
    st[s].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[s].stage = s ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    st[s].module = p.mods[s]; st[s].pName = "main";
  }
  if ((key.pad >> 4) == 1) st[1].module = p.modPre;
  if ((key.pad >> 4) == 2) st[1].module = p.modNoKill;
  const int32_t afVal = key.pad & 15;
  const VkSpecializationMapEntry afEntry{0, 0, 4};
  const VkSpecializationInfo afSpec{1, &afEntry, 4, &afVal};
  st[1].pSpecializationInfo = &afSpec;
  VkVertexInputBindingDescription bd[16]; VkVertexInputAttributeDescription ad[16];
  for (uint32_t i = 0; i < key.nattr; ++i) {
    bd[i] = {i, key.attr[i].stride, VK_VERTEX_INPUT_RATE_VERTEX};
    ad[i] = {key.attr[i].loc, i, key.attr[i].fmt, 0};
  }
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vi.vertexBindingDescriptionCount = key.nattr; vi.pVertexBindingDescriptions = bd;
  vi.vertexAttributeDescriptionCount = key.nattr; vi.pVertexAttributeDescriptions = ad;
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VkPrimitiveTopology(key.topo);
  VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vs.viewportCount = 1; vs.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f;
  rs.cullMode = key.cull; rs.frontFace = VkFrontFace(key.front);
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  ds.depthTestEnable = key.depthTest; ds.depthWriteEnable = key.depthTest && key.depthWrite; ds.depthCompareOp = VkCompareOp(key.depthFunc);
  VkPipelineColorBlendAttachmentState cba{};
  cba.blendEnable = key.blend;
  cba.srcColorBlendFactor = VkBlendFactor(key.srcRGB); cba.dstColorBlendFactor = VkBlendFactor(key.dstRGB); cba.colorBlendOp = VkBlendOp(key.eqRGB);
  cba.srcAlphaBlendFactor = VkBlendFactor(key.srcA); cba.dstAlphaBlendFactor = VkBlendFactor(key.dstA); cba.alphaBlendOp = VkBlendOp(key.eqA);
  cba.colorWriteMask = key.colorMask;
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = key.color != VK_FORMAT_UNDEFINED ? 1 : 0; cb.pAttachments = &cba;
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount = 2; dy.pDynamicStates = dyn;
  VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.stageCount = 2; ci.pStages = st; ci.pVertexInputState = &vi; ci.pInputAssemblyState = &ia; ci.pViewportState = &vs;
  ci.pRasterizationState = &rs; ci.pMultisampleState = &ms; ci.pDepthStencilState = &ds; ci.pColorBlendState = &cb; ci.pDynamicState = &dy;
  ci.layout = p.layout;
  ci.renderPass = GetRenderPass(key.color, key.depth, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE);
  VkPipeline pipe = VK_NULL_HANDLE;
  static const bool timeShaders = std::getenv("NIER_SHADER_TIMING") != nullptr;
  static const bool timeStalls = Env("NIER_STALL_MS");
  const auto start = (timeShaders || timeStalls) ? Clock::now() : Clock::time_point{};
  VKCHECK(vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &ci, nullptr, &pipe));
  if (timeShaders || timeStalls) {
    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    g_pipelineCreateMs += ms;
    if (timeShaders && ms>=10) std::fprintf(stderr,"[nier-shader-time] pipeline %u %.2f ms\n",key.prog,ms);
  }
  return pipe;
}

// GL program names change between sessions. Vulkan pipeline compatibility here
// is determined by the exact stage binaries, descriptor layout and fixed state.
struct PipelineRecipe {
  StageCode vertex, fragment;
  uint64_t bindings;
  PipeKey state;
  bool operator==(const PipelineRecipe& b) const {
    return vertex==b.vertex && fragment==b.fragment && bindings==b.bindings &&
           PipelineEqual{}(state,b.state);
  }
};
struct RecipeHash {
  size_t operator()(const PipelineRecipe& k) const {
    return PipelineHash{}(k.state) ^ size_t(k.vertex.content + 31*k.fragment.content + k.bindings);
  }
};
// 384 enchia na própria vila e expulsava os pipelines das outras áreas (log do dono, 29/11: 384 de 384 ao abrir).
constexpr size_t kRecipeLimit = 2048;
std::vector<PipelineRecipe> g_recipes;
std::unordered_map<PipelineRecipe,VkPipeline,RecipeHash> g_readyRecipes;
nxgl::PipelineCacheFile g_recipeFile;
bool g_collectRecipes = false, g_recipesDirty = false;
unsigned g_recipeHits = 0;

VkPipeline GetPipeline(GProg& p, const PipeKey& key) {
  auto it = g_pipelines.find(key);
  if (it != g_pipelines.end()) return it->second;
  const unsigned variant = key.pad >> 4;
  PipelineRecipe recipe{p.code[0],p.code[1+variant],p.samplerMask,key};
  recipe.state.prog = 0;
  const bool cacheable = g_collectRecipes && recipe.vertex.file && recipe.fragment.file;
  if (cacheable) {
    auto warmed = g_readyRecipes.find(recipe);
    if (warmed != g_readyRecipes.end()) {
      g_pipelines.emplace(key,warmed->second);
      ++g_recipeHits;
      return warmed->second;
    }
  }
  const VkPipeline pipe = CreatePipeline(p,key);
  if (pipe) {
    g_pipelines.emplace(key,pipe);
    ++g_stats.pipelinesCreated;
    if (cacheable) {
      // Record only from the normal render path; a cache miss always draws normally.
      if (std::find(g_recipes.begin(),g_recipes.end(),recipe)==g_recipes.end()) {
        if (g_recipes.size()==kRecipeLimit) g_recipes.erase(g_recipes.begin());
        g_recipes.push_back(recipe);
        g_recipesDirty=true;
      }
    }
  }
  return pipe;
}

VkSampler GetSampler(const GTex& t) {
  uint64_t key = uint64_t(t.minF) | uint64_t(t.magF) << 16 | uint64_t(t.wrapS) << 32 | uint64_t(t.wrapT) << 48;
  key ^= uint64_t(t.levels) * 0x9E3779B97F4A7C15ull;
  auto it = g_samplers.find(key);
  if (it != g_samplers.end()) return it->second;
  auto wrap = [](GLint w) { return w == GL_CLAMP_TO_EDGE ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : w == GL_MIRRORED_REPEAT ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_REPEAT; };
  VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  ci.magFilter = t.magF == GL_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  bool minNearest = t.minF == GL_NEAREST || t.minF == GL_NEAREST_MIPMAP_NEAREST || t.minF == GL_NEAREST_MIPMAP_LINEAR;
  ci.minFilter = minNearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  bool mip = t.minF != GL_NEAREST && t.minF != GL_LINEAR;
  ci.mipmapMode = (t.minF == GL_NEAREST_MIPMAP_LINEAR || t.minF == GL_LINEAR_MIPMAP_LINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  ci.addressModeU = wrap(t.wrapS); ci.addressModeV = wrap(t.wrapT); ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  ci.minLod = 0; ci.maxLod = mip ? 1000.0f : 0.25f;  // GL: sem filtro de mip = só o nível base
  VkSampler s; VKCHECK(vkCreateSampler(V.dev, &ci, nullptr, &s));
  g_samplers[key] = s;
  return s;
}

VkDescriptorSetLayout TexLayout(uint64_t mask) {
  auto it = g_texLayouts.find(mask);
  if (it != g_texLayouts.end()) return it->second;
  std::vector<VkDescriptorSetLayoutBinding> b;
  for (uint32_t i = 0; i < 64; ++i)
    if (mask & (1ull << i)) b.push_back({i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VkShaderStageFlags(i >= 32 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT), nullptr});
  VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  ci.bindingCount = uint32_t(b.size()); ci.pBindings = b.data();
  VkDescriptorSetLayout l; VKCHECK(vkCreateDescriptorSetLayout(V.dev, &ci, nullptr, &l));
  g_texLayouts[mask] = l;
  return l;
}

// ------------------------------------------------------------------------------------------------ glslang
// Limites padrão do glslang (DefaultTBuiltInResource), escritos aqui porque o glslang 11 do SDK não traz a função.
const glslang_resource_t* DefaultResource() {
  static glslang_resource_t r = [] {
    glslang_resource_t x{};
    x.max_lights = 32; x.max_clip_planes = 6; x.max_texture_units = 32; x.max_texture_coords = 32; x.max_vertex_attribs = 64;
    x.max_vertex_uniform_components = 4096; x.max_varying_floats = 64; x.max_vertex_texture_image_units = 32;
    x.max_combined_texture_image_units = 80; x.max_texture_image_units = 32; x.max_fragment_uniform_components = 4096;
    x.max_draw_buffers = 32; x.max_vertex_uniform_vectors = 128; x.max_varying_vectors = 8; x.max_fragment_uniform_vectors = 16;
    x.max_vertex_output_vectors = 16; x.max_fragment_input_vectors = 15; x.min_program_texel_offset = -8; x.max_program_texel_offset = 7;
    x.max_clip_distances = 8; x.max_compute_work_group_count_x = 65535; x.max_compute_work_group_count_y = 65535;
    x.max_compute_work_group_count_z = 65535; x.max_compute_work_group_size_x = 1024; x.max_compute_work_group_size_y = 1024;
    x.max_compute_work_group_size_z = 64; x.max_compute_uniform_components = 1024; x.max_compute_texture_image_units = 16;
    x.max_compute_image_uniforms = 8; x.max_compute_atomic_counters = 8; x.max_compute_atomic_counter_buffers = 1;
    x.max_varying_components = 60; x.max_vertex_output_components = 64; x.max_geometry_input_components = 64;
    x.max_geometry_output_components = 128; x.max_fragment_input_components = 128; x.max_image_units = 8;
    x.max_combined_image_units_and_fragment_outputs = 8; x.max_combined_shader_output_resources = 8; x.max_image_samples = 0;
    x.max_vertex_image_uniforms = 0; x.max_tess_control_image_uniforms = 0; x.max_tess_evaluation_image_uniforms = 0;
    x.max_geometry_image_uniforms = 0; x.max_fragment_image_uniforms = 8; x.max_combined_image_uniforms = 8;
    x.max_geometry_texture_image_units = 16; x.max_geometry_output_vertices = 256; x.max_geometry_total_output_components = 1024;
    x.max_geometry_uniform_components = 1024; x.max_geometry_varying_components = 64; x.max_tess_control_input_components = 128;
    x.max_tess_control_output_components = 128; x.max_tess_control_texture_image_units = 16; x.max_tess_control_uniform_components = 1024;
    x.max_tess_control_total_output_components = 4096; x.max_tess_evaluation_input_components = 128;
    x.max_tess_evaluation_output_components = 128; x.max_tess_evaluation_texture_image_units = 16;
    x.max_tess_evaluation_uniform_components = 1024; x.max_tess_patch_components = 120; x.max_patch_vertices = 32;
    x.max_tess_gen_level = 64; x.max_viewports = 16; x.max_vertex_atomic_counters = 0; x.max_tess_control_atomic_counters = 0;
    x.max_tess_evaluation_atomic_counters = 0; x.max_geometry_atomic_counters = 0; x.max_fragment_atomic_counters = 8;
    x.max_combined_atomic_counters = 8; x.max_atomic_counter_bindings = 1; x.max_vertex_atomic_counter_buffers = 0;
    x.max_tess_control_atomic_counter_buffers = 0; x.max_tess_evaluation_atomic_counter_buffers = 0;
    x.max_geometry_atomic_counter_buffers = 0; x.max_fragment_atomic_counter_buffers = 1; x.max_combined_atomic_counter_buffers = 1;
    x.max_atomic_counter_buffer_size = 16384; x.max_transform_feedback_buffers = 4; x.max_transform_feedback_interleaved_components = 64;
    x.max_cull_distances = 8; x.max_combined_clip_and_cull_distances = 8; x.max_samples = 4;
    x.max_mesh_output_vertices_nv = 256; x.max_mesh_output_primitives_nv = 512; x.max_mesh_work_group_size_x_nv = 32;
    x.max_mesh_work_group_size_y_nv = 1; x.max_mesh_work_group_size_z_nv = 1; x.max_task_work_group_size_x_nv = 32;
    x.max_task_work_group_size_y_nv = 1; x.max_task_work_group_size_z_nv = 1; x.max_mesh_view_count_nv = 4; x.maxDualSourceDrawBuffersEXT = 1;
    x.limits.non_inductive_for_loops = true; x.limits.while_loops = true; x.limits.do_while_loops = true;
    x.limits.general_uniform_indexing = true; x.limits.general_attribute_matrix_vector_indexing = true;
    x.limits.general_varying_indexing = true; x.limits.general_sampler_indexing = true; x.limits.general_variable_indexing = true;
    x.limits.general_constant_matrix_vector_indexing = true;
    return x;
  }();
  return &r;
}

std::once_flag g_glslangInit;
std::string g_spirvCacheDir;
// Cada arquivo SPIR-V avulso custava ~5-10 ms de espera no cartão (exFAT, pasta com centenas de entradas) no meio do
// giro da câmera. Uma thread lê a pasta inteira para a memória na abertura (teto 24 MB); o desenho consulta o mapa.
std::mutex g_spvMutex; std::unordered_map<uint64_t, std::vector<uint32_t>> g_spvMemory;
size_t g_spvMemoryBytes = 0;
constexpr size_t kSpvMemoryLimit = 24u << 20;
void RememberSpirv(uint64_t key, const std::vector<uint32_t>& words) {
  const size_t bytes = words.size() * sizeof(uint32_t);
  std::lock_guard lock(g_spvMutex);
  if (bytes <= kSpvMemoryLimit - g_spvMemoryBytes && g_spvMemory.try_emplace(key, words).second)
    g_spvMemoryBytes += bytes;
}
std::string SpirvPath(uint64_t key) {
  char name[32]; std::snprintf(name,sizeof name,"/%016llx.spv",(unsigned long long)key);
  return g_spirvCacheDir + name;
}
bool ReadSpirv(const std::string& path,std::vector<uint32_t>& out) {
  FILE* f=std::fopen(path.c_str(),"rb");
  if (!f) return false;
  bool ok=false;
  if (!std::fseek(f,0,SEEK_END)) {
    const long bytes=std::ftell(f);
    if (bytes>=20 && bytes<=16*1024*1024 && bytes%4==0 && !std::fseek(f,0,SEEK_SET)) {
      out.resize(size_t(bytes)/4);
      ok=std::fread(out.data(),1,size_t(bytes),f)==size_t(bytes) && out.front()==0x07230203u;
    }
  }
  std::fclose(f);
  if (!ok) out.clear();
  return ok;
}
void PreloadSpirv() {
  if (g_spirvCacheDir.empty() || Env("NXGL_NO_SPV_PRELOAD")) return;
  std::thread([dir = g_spirvCacheDir] {
    size_t total = 0, files = 0;
    if (DIR* d = opendir(dir.c_str())) {
      while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.size() != 20 || name.compare(16, 4, ".spv")) continue;
        std::vector<uint32_t> code;
        if (!ReadSpirv(dir + "/" + name, code)) continue;
        RememberSpirv(std::strtoull(name.c_str(), nullptr, 16), code);
        total += code.size() * sizeof(uint32_t); ++files;
        if (total >= kSpvMemoryLimit) break;
      }
      closedir(d);
    }
    std::fprintf(stderr, "[nxgl] shaders em memória: %zu arquivos, %zu KB\n", files, total >> 10);
  }).detach();
}
bool CompileSpirvStage(const std::string& src, bool fragment, std::vector<uint32_t>& out, std::string& log,
                       const std::string& cachePath) {
  if (!cachePath.empty() && ReadSpirv(cachePath, out)) return true;
  std::call_once(g_glslangInit, [] { glslang_initialize_process(); });
  glslang_input_t in{};
  in.language = GLSLANG_SOURCE_GLSL;
  in.stage = fragment ? GLSLANG_STAGE_FRAGMENT : GLSLANG_STAGE_VERTEX;
  in.client = GLSLANG_CLIENT_VULKAN; in.client_version = GLSLANG_TARGET_VULKAN_1_1;
  in.target_language = GLSLANG_TARGET_SPV; in.target_language_version = GLSLANG_TARGET_SPV_1_3;
  in.code = src.c_str(); in.default_version = 310; in.default_profile = GLSLANG_ES_PROFILE;
  in.messages = glslang_messages_t(GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT);
  in.resource = DefaultResource();
  glslang_shader_t* sh = glslang_shader_create(&in);
  bool ok = glslang_shader_preprocess(sh, &in) && glslang_shader_parse(sh, &in);
  if (!ok) { log = glslang_shader_get_info_log(sh); glslang_shader_delete(sh); return false; }
  glslang_program_t* pr = glslang_program_create();
  glslang_program_add_shader(pr, sh);
  ok = glslang_program_link(pr, GLSLANG_MSG_SPV_RULES_BIT | GLSLANG_MSG_VULKAN_RULES_BIT);
  if (!ok) { log = glslang_program_get_info_log(pr); glslang_program_delete(pr); glslang_shader_delete(sh); return false; }
  glslang_program_SPIRV_generate(pr, in.stage);
  out.resize(glslang_program_SPIRV_get_size(pr));
  if (out.empty()) { log = "SPIR-V vazio"; glslang_program_delete(pr); glslang_shader_delete(sh); return false; }
  glslang_program_SPIRV_get(pr, out.data());
  glslang_program_delete(pr); glslang_shader_delete(sh);
  if (!cachePath.empty()) {
    std::string tmp = cachePath + ".XXXXXX";
    const int fd = mkstemp(tmp.data());
    if (fd >= 0) {
      if (FILE* file = fdopen(fd, "wb")) {
        const bool written = std::fwrite(out.data(), 4, out.size(), file) == out.size();
        const bool closed = std::fclose(file) == 0;
        if (!written || !closed || std::rename(tmp.c_str(), cachePath.c_str()) != 0) std::remove(tmp.c_str());
      } else {
        close(fd);
        std::remove(tmp.c_str());
      }
    }
  }
  return true;
}

struct SpirvJob {
  struct Result { std::vector<uint32_t> code; std::string log; bool ok = false; };
  uint64_t key = 0;
  Result result;
  std::future<Result> pending;

  bool Finish(std::vector<uint32_t>& out, std::string& log, StageCode* identity) {
    if (pending.valid()) result = pending.get();
    out = std::move(result.code);
    log = std::move(result.log);
    if (result.ok && identity && g_collectRecipes)
      *identity = {key, Fnv(out.data(), out.size() * sizeof(uint32_t))};
    return result.ok;
  }
};

SpirvJob PrepareSpirv(const std::string& src, bool fragment) {
  SpirvJob job;
  job.key = Fnv(src.data(), src.size(), fragment ? 7 : 3);
  const std::string path = g_spirvCacheDir.empty() ? std::string{} : SpirvPath(job.key);
  if (!path.empty()) {
    std::lock_guard lock(g_spvMutex);
    if (auto found = g_spvMemory.find(job.key); found != g_spvMemory.end()) {
      job.result.code = found->second;
      job.result.ok = true;
      return job;
    }
  }
  auto compile = [src, fragment, path, key = job.key] {
    SpirvJob::Result result;
    result.ok = CompileSpirvStage(src, fragment, result.code, result.log, path);
    if (result.ok && !path.empty() && ShaderWorkerOn()) RememberSpirv(key, result.code);
    return result;
  };
  if (ShaderWorkerOn()) job.pending = ShaderJobs().Post(std::move(compile));
  else job.result = compile();
  return job;
}

bool CompileSpirv(const std::string& src, bool fragment, std::vector<uint32_t>& out, std::string& log,
                  StageCode* identity = nullptr) {
  return PrepareSpirv(src, fragment).Finish(out, log, identity);
}

// Recipe files are private to the backend ABI and to the exact Vulkan driver.
struct RecipeHeader {
  uint32_t magic, version, vendor, device, driver, count;
  uint8_t uuid[VK_UUID_SIZE];
  uint64_t checksum;
};
RecipeHeader RecipeIdentity() {
  RecipeHeader h{0x4e57524d,1,V.props.vendorID,V.props.deviceID,V.props.driverVersion};
  std::memcpy(h.uuid,V.props.pipelineCacheUUID,sizeof h.uuid);
  return h;
}

void ReadRecipes(const std::string& path) {
  FILE* file = std::fopen(path.c_str(),"rb");
  if (!file) return;
  RecipeHeader h{}, expected = RecipeIdentity();
  if (std::fread(&h,sizeof h,1,file)==1 &&
      !std::memcmp(&h,&expected,offsetof(RecipeHeader,count)) &&
      !std::memcmp(h.uuid,expected.uuid,sizeof h.uuid) && h.count && h.count<=kRecipeLimit) {
    std::vector<PipelineRecipe> recipes(h.count);
    if (std::fread(recipes.data(),sizeof(PipelineRecipe),recipes.size(),file)==recipes.size() &&
        std::fgetc(file)==EOF && h.checksum==Fnv(recipes.data(),recipes.size()*sizeof(PipelineRecipe)) &&
        std::all_of(recipes.begin(),recipes.end(),[](const PipelineRecipe& recipe) {
          const PipeKey& k=recipe.state;
          return recipe.vertex.file && recipe.fragment.file && k.prog==0 && k.nattr<=16 &&
                 (k.pad>>4)<=2 && (k.pad&15)<=8 && k.topo<=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
        })) g_recipes=std::move(recipes);
  }
  std::fclose(file);
}

void SaveRecipes() {
  RecipeHeader h=RecipeIdentity();
  h.count=uint32_t(g_recipes.size());
  const size_t size=g_recipes.size()*sizeof(PipelineRecipe);
  h.checksum=Fnv(g_recipes.data(),size);
  std::vector<uint8_t> bytes(sizeof h+size);
  std::memcpy(bytes.data(),&h,sizeof h);
  std::memcpy(bytes.data()+sizeof h,g_recipes.data(),size);
  g_recipeFile.submit(std::move(bytes));
  g_recipesDirty=false;
}

void PrepareKnownPipelines() {
  const char* path=std::getenv("NXGL_PIPELINE_CACHE");
  if (!path || !*path || g_spirvCacheDir.empty()) return;
  const std::string filename=std::string(path)+".warm";
  ReadRecipes(filename);
  g_recipeFile.start(filename,{});
  g_collectRecipes=true;
  if (g_recipes.empty() || Env("NXGL_SKIP_PIPELINE_WARMUP")) return;
  const auto start=Clock::now();
  std::map<std::pair<uint64_t,uint64_t>,VkShaderModule> modules;
  std::map<uint64_t,VkPipelineLayout> layouts;
  auto module=[&](StageCode code) {
    auto [it,inserted]=modules.try_emplace({code.file,code.content},VK_NULL_HANDLE);
    if (inserted) {
      std::vector<uint32_t> words;
      if (ReadSpirv(SpirvPath(code.file),words) &&
          Fnv(words.data(),words.size()*4)==code.content) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize=words.size()*4; ci.pCode=words.data();
        VKCHECK(vkCreateShaderModule(V.dev,&ci,nullptr,&it->second));
      }
    }
    return it->second;
  };
  for (auto it=g_recipes.rbegin(); it!=g_recipes.rend(); ++it) {
    if (Clock::now()-start>=std::chrono::seconds(6)) break;
    GProg program{};
    program.mods[0]=module(it->vertex);
    program.mods[1]=module(it->fragment);
    if (!program.mods[0] || !program.mods[1]) continue;
    program.modPre=program.modNoKill=program.mods[1];
    auto [layout,inserted]=layouts.try_emplace(it->bindings,VK_NULL_HANDLE);
    if (inserted) {
      const VkDescriptorSetLayout sets[]={g_uboLayout,TexLayout(it->bindings)};
      VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
      info.setLayoutCount=2; info.pSetLayouts=sets;
      VKCHECK(vkCreatePipelineLayout(V.dev,&info,nullptr,&layout->second));
    }
    program.layout=layout->second;
    if (program.layout) {
      if (VkPipeline pipe=CreatePipeline(program,it->state)) g_readyRecipes.emplace(*it,pipe);
    }
  }
  for (const auto& entry:modules) vkDestroyShaderModule(V.dev,entry.second,nullptr);
  for (const auto& entry:layouts) vkDestroyPipelineLayout(V.dev,entry.second,nullptr);
  std::fprintf(stderr,"[nier-warm] prepared=%zu known=%zu startup_ms=%.1f\n",
      g_readyRecipes.size(),g_recipes.size(),std::chrono::duration<double,std::milli>(Clock::now()-start).count());
}

// ------------------------------------------------------------------------------------------------ fim de quadro
// A GPU não volta mais: registra, devolve a tela do menu e encerra. O jogo não tem como continuar (a lógica espera o
// desenho), e a saída normal espera esta mesma thread. alarm(): se até a troca de tela travar, o processo acaba assim mesmo.
[[noreturn]] void GpuFatal(const char* what, double seconds) {
  std::fprintf(stderr, "[nxgl] GPU sem resposta em %s (%.1f s, quadro %llu): encerrando o jogo\n", what, seconds,
               (unsigned long long)g_frameSerial);
  std::fflush(nullptr);
  std::signal(SIGALRM, SIG_DFL);
  alarm(2);
  nxgl::display::Restore();
  _exit(70);
}
void StartWatchdog() {
  const char* v = std::getenv("NXGL_GPU_TIMEOUT_S");  // 0 desliga
  nxgl::Watchdog().Start(v ? std::atof(v) : 10.0, [](const char* what, double s) { GpuFatal(what, s); });
}
void WaitSlot(Slot& s) {
  if (!s.pending) return;
  auto t0 = Clock::now();
  {
    nxgl::GpuWatchdog::Guard guard(nxgl::Watchdog(), nxgl::GpuWatchdog::kRender, "vkWaitForFences");
    const VkResult r = vkWaitForFences(V.dev, 1, &s.fence, VK_TRUE, UINT64_MAX);
    if (r == VK_ERROR_DEVICE_LOST) GpuFatal("vkWaitForFences: dispositivo perdido", 0);
    VKCHECK(r);
  }
  g_stats.gpuWaitMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  s.pending = false;
}

void Submit(bool wait) {
  FlushPass();
  if (!g_recording) BeginRecording();
  Slot& s = Cur();
  VKCHECK(vkEndCommandBuffer(s.pre));
  VKCHECK(vkEndCommandBuffer(s.main));
  VkCommandBuffer cbs[2] = {s.pre, s.main};
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = g_preUsed ? 2 : 1;
  si.pCommandBuffers = g_preUsed ? cbs : &s.main;
  VKCHECK(vkResetFences(V.dev, 1, &s.fence));
  {
    nxgl::GpuWatchdog::Guard guard(nxgl::Watchdog(), nxgl::GpuWatchdog::kRender, "vkQueueSubmit");
    const VkResult r = vkQueueSubmit(V.queue, 1, &si, s.fence);
    if (r == VK_ERROR_DEVICE_LOST) GpuFatal("vkQueueSubmit: dispositivo perdido", 0);
    VKCHECK(r);
  }
  ++g_queueSubmits;
  ++g_stats.submits;
  s.pending = true;
  g_recording = false;
  ++g_batch;
  if (wait) {
    WaitSlot(s);
    // mesmo quadro: os anéis continuam (só os buffers de comando são regravados)
    VKCHECK(vkResetCommandPool(V.dev, s.pool, 0));
  }
}

void ReadProfile(Slot& s) {
  if (!s.queries || s.queryCount < 2) { s.queryCount = 0; s.passInfo.clear(); return; }
  std::vector<uint64_t> ts(s.queryCount);
  if (vkGetQueryPoolResults(V.dev, s.queries, 0, s.queryCount, ts.size() * 8, ts.data(), 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    const double tick = V.props.limits.timestampPeriod / 1e6;  // ns -> ms
    if (g_prof.size() < s.passInfo.size()) g_prof.resize(s.passInfo.size());
    for (size_t i = 0; i < s.passInfo.size(); ++i) {
      const auto& pi = s.passInfo[i];
      double ms = double(ts[pi.query] - ts[pi.query - 1]) * tick;
      auto& a = g_prof[i]; a.ms += ms; ++a.n; a.w = pi.w; a.h = pi.h; a.draws = pi.draws; a.cc = pi.clearColor; a.cd = pi.clearDepth; a.d = pi.depth; a.prog = pi.prog;
    }
    g_profFrameMs += double(ts[s.queryCount - 1] - ts[0]) * tick; ++g_profFrames;
    if (g_profFrames >= 60) {
      std::vector<size_t> idx(g_prof.size()); for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
      std::sort(idx.begin(), idx.end(), [](size_t a, size_t b) { return g_prof[a].ms > g_prof[b].ms; });
      std::fprintf(stderr, "[nxgl-gpu] %.2f ms/quadro de GPU em %zu passes; maiores:", g_profFrameMs / double(g_profFrames), g_prof.size());
      for (size_t k = 0; k < idx.size() && k < 30; ++k) { const auto& a = g_prof[idx[k]]; if (!a.n) continue;
        std::fprintf(stderr, " | #%zu %ux%u %ud p%u %s%s%s %.2f", idx[k], a.w, a.h, a.draws, a.prog, a.d ? "Z" : "", a.cc ? "c" : "", a.cd ? "z" : "", a.ms / double(a.n)); }
      std::fprintf(stderr, "\n");
      static const bool all = std::getenv("NXGL_GPU_PROFILE") && std::getenv("NXGL_GPU_PROFILE")[0] == '2';  // todos os passes, na ordem
      if (all) for (size_t k = 0; k < g_prof.size(); ++k) { const auto& a = g_prof[k]; if (a.n) std::fprintf(stderr, "[nxgl-gpu-passe] #%zu %ux%u %ud p%u %s%s%s %.2f\n", k, a.w, a.h, a.draws, a.prog, a.d ? "Z" : "", a.cc ? "c" : "", a.cd ? "z" : "", a.ms / double(a.n)); }
      g_prof.clear(); g_profFrameMs = 0; g_profFrames = 0;
    }
  }
  s.queryCount = 0; s.passInfo.clear();
}

void ReadPipeStats(Slot& s) {
  if (!s.stats || !s.statCount) { s.statCount = 0; s.statProg.clear(); return; }
  std::vector<uint64_t> r(size_t(s.statCount) * 2);  // vértice, fragmento (ordem dos bits)
  if (vkGetQueryPoolResults(V.dev, s.stats, 0, s.statCount, r.size() * 8, r.data(), 16, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    for (uint32_t i = 0; i < s.statCount; ++i) { auto& p = g_progStats[s.statProg[i]]; p.vert += double(r[2 * i]); p.frag += double(r[2 * i + 1]); p.draws += 1; }
    if (++g_progStatFrames == 30) {
      std::vector<std::pair<double, uint32_t>> v; for (auto& [id, ps] : g_progStats) v.push_back({ps.frag, id});
      std::sort(v.rbegin(), v.rend());
      std::fprintf(stderr, "[nxgl-ps] pixels de PS por quadro, por programa:");
      for (auto& [f, id] : v) std::fprintf(stderr, " p%u=%.0f/%.1fd/%.0fv", id, f / 30.0, g_progStats[id].draws / 30.0, g_progStats[id].vert / 30.0);
      std::fprintf(stderr, "\n");
      g_progStats.clear(); g_progStatFrames = 0;
    }
  }
  s.statCount = 0; s.statProg.clear();
}

extern std::vector<uint32_t> g_visIdx;
void ReadCoverage(Slot& s) {
  if (!s.occ || !s.occCount) { s.occCount = 0; s.occTag.clear(); s.preKeys.clear(); return; }
  std::vector<uint64_t> r(s.occCount);
  if (vkGetQueryPoolResults(V.dev, s.occ, 0, s.occCount, r.size() * 8, r.data(), 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    if (Env("NXGL_VIS_PROBE")) {
      uint64_t tot = 0, hid = 0, small = 0; uint32_t nh = 0, n = 0, ns = 0; size_t k = 0;
      for (uint32_t i = 0; i < s.occCount; ++i) if (s.occTag[i] == -1000 && k < g_visIdx.size()) { const uint32_t c = g_visIdx[k++]; ++n; tot += c; if (!r[i]) { ++nh; hid += c; } else if (r[i] < 60) { ++ns; small += c; } }
      if (n) std::fprintf(stderr, "[nxgl-visivel] %u desenhos opacos, %llu índices; %u sem nenhum pixel (%llu índices); %u com menos de 60 px (%llu índices)\n", n, (unsigned long long)tot, nh, (unsigned long long)hid, ns, (unsigned long long)small);
    }
    for (uint32_t i = 0; i < s.occCount; ++i) if (s.occTag[i] >= kOccBase) g_occResults.push_back({s.occTag[i] - kOccBase, r[i] != 0});
    int64_t sum[16]; bool seen[16] = {};
    for (auto& v : sum) v = 0;
    for (uint32_t i = 0; i < s.occCount; ++i) { const int t = s.occTag[i]; if (t >= 0 && t < 16) { sum[t] += int64_t(r[i]); seen[t] = true; } }
    for (int t = 0; t < 16; ++t) if (seen[t]) g_coverage[t] = sum[t];
    if (!s.preKeys.empty()) {
      static const double kv = std::getenv("NXGL_PREPASS_KV") ? std::atof(std::getenv("NXGL_PREPASS_KV")) : 0.5;
      static const double thrOn = std::getenv("NXGL_PREPASS_ON") ? std::atof(std::getenv("NXGL_PREPASS_ON")) : 15000, thrOff = thrOn / 3;
      static const bool dbg = Env("NXGL_PREPASS_DEBUG");
      std::vector<int64_t> acc(s.preKeys.size() * 2, 0);
      for (uint32_t i = 0; i < s.occCount; ++i) { const int t = s.occTag[i] - 16; if (s.occTag[i] < kOccBase && t >= 0 && size_t(t) < acc.size()) acc[size_t(t)] += int64_t(r[i]); }
      for (size_t i = 0; i < s.preKeys.size(); ++i) {
        const auto& k = s.preKeys[i];
        PreStat& ps = g_pre[k.key];
        ps.s = acc[2 * i]; ps.v = acc[2 * i + 1];
        const double gain = double(ps.s) * (1.0 - k.ratio) - double(ps.v) - double(k.indices) * kv;
        const bool on = gain > (ps.on ? thrOff : thrOn);
        if (dbg && on != ps.on) std::fprintf(stderr, "[nxgl-pre] prog %u idx %u: S %lld V %lld razão %.2f saldo %.0f -> %s\n", uint32_t(k.key >> 32), uint32_t(k.key), (long long)ps.s, (long long)ps.v, k.ratio, gain, on ? "liga" : "desliga");
        ps.stable = on != ps.on ? 0 : uint8_t(std::min(ps.stable + 1, 200));
        ps.on = on;
      }
    }
  }
  s.occCount = 0; s.occTag.clear(); s.preKeys.clear();
}

void ResetSlot(Slot& s) {
  WaitSlot(s);
  ReadPipeStats(s);
  ReadCoverage(s);
  if (GpuProfile()) ReadProfile(s);
  if (!s.readbacks.empty()) {
    vmaInvalidateAllocation(V.vma, s.stream.alloc, 0, VK_WHOLE_SIZE);
    auto rb = std::move(s.readbacks); s.readbacks.clear();
    for (auto& r : rb) r.done(r.ptr);
  }
  VKCHECK(vkResetCommandPool(V.dev, s.pool, 0));
  for (auto& f : s.deletions) f();
  s.deletions.clear();
  for (auto& [b, a] : s.overflow) vmaDestroyBuffer(V.vma, b, a);
  s.overflow.clear();
  s.stream.head = 0; s.uniform.head = 0;
  s.setCache.clear();
  VKCHECK(vkResetDescriptorPool(V.dev, s.dpool, 0));
  VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool = s.dpool; ai.descriptorSetCount = 1; ai.pSetLayouts = &g_uboLayout;
  VKCHECK(vkAllocateDescriptorSets(V.dev, &ai, &s.uboSet));
  VkDescriptorBufferInfo bi[2] = {{s.uniform.buf, 0, 16384}, {s.uniform.buf, 0, 16384}};
  VkWriteDescriptorSet w[2]{};
  for (int i = 0; i < 2; ++i) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = s.uboSet; w[i].dstBinding = uint32_t(i); w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; w[i].pBufferInfo = &bi[i]; }
  vkUpdateDescriptorSets(V.dev, 2, w, 0, nullptr);
}

nxgl::PipelineCacheFile g_pipelineFile;
void SavePipelineCache() {
  const char* pc = std::getenv("NXGL_PIPELINE_CACHE");
  if (!pc || !V.pcache) return;
  // vkGetPipelineCacheData pode correr junto com vkCreateGraphicsPipelines (o cache só exige sincronização no merge e
  // na destruição), então a cópia de alguns MB não precisa parar o desenho.
  g_pipelineFile.request([dev = V.dev, cache = V.pcache]() -> std::vector<uint8_t> {
    size_t n = 0;
    if (vkGetPipelineCacheData(dev, cache, &n, nullptr) != VK_SUCCESS || !n) return {};
    std::vector<uint8_t> d(n);
    if (vkGetPipelineCacheData(dev, cache, &n, d.data()) != VK_SUCCESS) return {};
    d.resize(n);
    return d;
  });
}

void EndFrame() {
  if (g_recipesDirty && g_frameSerial%16==0) SaveRecipes();
  struct ResetPassIndex { ~ResetPassIndex() { g_passInFrame = 0; } } resetPassIndex;
  {  // pipelines novos: grava o cache depois de 120 quadros sem pipeline novo (fora dos picos de compilação)
    static uint64_t sincePipe = 0, created = 0, savedAt = 0, sinceSave = 0;
    if (g_stats.pipelinesCreated) { created += g_stats.pipelinesCreated; sincePipe = 0; } else ++sincePipe;
    // Área que cria pipeline a toda hora nunca chega aos 120 quadros calmos: grava também a cada 600, senão sair do jogo
    // ali (SELECT+START) perde tudo o que foi compilado e os soluços voltam na próxima vez.
    ++sinceSave;
    if (created != savedAt && (sincePipe == 120 || sinceSave >= 600)) { SavePipelineCache(); savedAt = created; sinceSave = 0; }
  }
  {  // resumo do driver a cada 120 quadros
    static uint64_t frames = 0; static nxgl::Stats acc;
    acc.passes += g_stats.passes; acc.draws += g_stats.draws; acc.pipelinesCreated += g_stats.pipelinesCreated; acc.descriptorSets += g_stats.descriptorSets;
    acc.uniformBytes += g_stats.uniformBytes; acc.uploadBytes += g_stats.uploadBytes; acc.readbacks += g_stats.readbacks; acc.submits += g_stats.submits;
    acc.gpuWaitMs += g_stats.gpuWaitMs; acc.depthElided += g_stats.depthElided; acc.loadsElided += g_stats.loadsElided; acc.prepassDraws += g_stats.prepassDraws;
    g_stats = nxgl::Stats{};
    if (++frames == 120) {
      if (g_recipeHits) std::fprintf(stderr,"[nier-warm] cumulative_hits=%u\n",g_recipeHits);
      const double f = 120.0;
      std::fprintf(stderr, "[nxgl] pré-passes por quadro: %.1f\n", acc.prepassDraws / f);
      std::fprintf(stderr, "[nxgl] por quadro: %.1f passes, %.0f desenhos, %.1f cargas de cor evitadas, %.1f profundidades retiradas, %.1f conjuntos de descritores, %.0f KB uniformes, %.0f KB envio, %.1f submissões, %.1f leituras; pipelines novos %llu; espera de cerca %.2f ms\n",
                   acc.passes / f, acc.draws / f, acc.loadsElided / f, acc.depthElided / f, acc.descriptorSets / f, acc.uniformBytes / f / 1024, acc.uploadBytes / f / 1024, acc.submits / f, acc.readbacks / f, (unsigned long long)acc.pipelinesCreated, acc.gpuWaitMs / f);
      frames = 0; acc = nxgl::Stats{};
    }
  }
  // Aquário: o quadro padrão (convenção GL, linha 0 = base) vai para o buffer de tela desvirado
  uint32_t scanIndex = 0; bool scan = false;
  if (nxgl::display::Active()) {
    FlushPass();
    BeginRecording();
    const bool direct = g_directPresent != 0;
    auto bit = g_texs.find(direct ? g_directPresent : kBackbuffer);
    g_directPresent = 0;
    if (bit != g_texs.end() && bit->second.img) {
      GTex& bb = bit->second;
      EnsureTransfer(bit->first, bb);
      VkImage dst = nxgl::display::Next(scanIndex);
      VkCommandBuffer cb = Cur().main;
      Barrier(cb, bb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = dst;
      b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
      VkImageBlit bl{};
      bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      // quadro padrão está na convenção GL (linha 0 = base): desvira; alvo interno já está de cima para baixo
      if (direct) { bl.srcOffsets[0] = {0, 0, 0}; bl.srcOffsets[1] = {int32_t(bb.w), int32_t(bb.h), 1}; }
      else { bl.srcOffsets[0] = {0, int32_t(bb.h), 0}; bl.srcOffsets[1] = {int32_t(bb.w), 0, 1}; }
      bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      bl.dstOffsets[1] = {int32_t(nxgl::display::Width()), int32_t(nxgl::display::Height()), 1};
      vkCmdBlitImage(cb, bb.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
      b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
      b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
      // NXGL_CAPTURE_DIR=<dir> (laboratório): o buffer de tela já pronto (exatamente o que a TV mostra), em PPM, a cada
      // NXGL_CAPTURE_EVERY s (padrão 5). Buffer de leitura próprio; gravado quando o quadro termina na GPU.
      if (const char* capDir = std::getenv("NXGL_CAPTURE_DIR")) {
        static const int every = std::getenv("NXGL_CAPTURE_EVERY") ? std::max(1, std::atoi(std::getenv("NXGL_CAPTURE_EVERY"))) : 5;
        static auto last = Clock::now() - std::chrono::seconds(every);
        static VkBuffer capBuf = VK_NULL_HANDLE; static VmaAllocation capAlloc = VK_NULL_HANDLE; static uint8_t* capPtr = nullptr; static bool capBusy = false;
        const uint32_t w = nxgl::display::Width(), h = nxgl::display::Height();
        if (!capBuf) {
          VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bci.size = VkDeviceSize(w) * h * 4; bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
          VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO; aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
          VmaAllocationInfo inf{}; if (vmaCreateBuffer(V.vma, &bci, &aci, &capBuf, &capAlloc, &inf) == VK_SUCCESS) capPtr = static_cast<uint8_t*>(inf.pMappedData);
        }
        if (capPtr && !capBusy && Clock::now() - last >= std::chrono::seconds(every)) {
          last = Clock::now(); capBusy = true;
          VkMemoryBarrier mb0{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb0.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb0.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
          vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb0, 0, nullptr, 0, nullptr);
          VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {w, h, 1};
          vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_GENERAL, capBuf, 1, &r);
          VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
          vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
          static unsigned shot = 0; const unsigned n = shot++; std::string dir = capDir;
          Cur().readbacks.push_back({capPtr, [w, h, n, dir](const uint8_t* px) {
            vmaInvalidateAllocation(V.vma, capAlloc, 0, VK_WHOLE_SIZE);
            char name[512]; std::snprintf(name, sizeof name, "%s/tela_%04u.ppm", dir.c_str(), n);
            if (FILE* f = std::fopen(name, "wb")) {
              std::fprintf(f, "P6\n%u %u\n255\n", w, h);
              std::vector<uint8_t> row(size_t(w) * 3);
              for (uint32_t y = 0; y < h; ++y) { const uint8_t* q = px + size_t(y) * w * 4; for (uint32_t x = 0; x < w; ++x) { row[x * 3] = q[x * 4 + 2]; row[x * 3 + 1] = q[x * 4 + 1]; row[x * 3 + 2] = q[x * 4]; } std::fwrite(row.data(), 1, row.size(), f); }
              std::fclose(f);
            }
            capBusy = false;
          }});
        }
      }
      bb.useBatch = g_batch;
      scan = true;
    }
  }
  Submit(false);
  if (scan) {
    nxgl::display::Present(scanIndex);
    ++g_queueSubmits;
  }
  g_cur = (g_cur + 1) % kSlots;
  ++g_frameSerial;
  ResetSlot(Cur());
  BeginRecording();
}

// ------------------------------------------------------------------------------------------------ passes
GLuint ColorOf(const GFbo* f) { return f ? f->color : kBackbuffer; }

std::vector<uint32_t> g_visIdx; uint32_t g_visBase = 0;
void FlushPass() {
  if (!P.open) return;
  P.open = false;
  BeginRecording();
  VkCommandBuffer cb = Cur().main;
  GTex* color = P.colorTex ? &g_texs[P.colorTex] : nullptr;
  GTex* depth = P.depthTex ? &g_texs[P.depthTex] : nullptr;
  if (P.ops.empty() && P.colorLoad == VK_ATTACHMENT_LOAD_OP_LOAD && P.depthLoad == VK_ATTACHMENT_LOAD_OP_LOAD) { P.ops.clear(); P.sampled.clear(); return; }
  // texturas amostradas -> leitura
  for (GLuint id : P.sampled) {
    if (id == P.colorTex || id == P.depthTex) continue;
    auto it = g_texs.find(id); if (it == g_texs.end() || !it->second.img) continue;
    GTex& t = it->second;
    if (t.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) Barrier(cb, t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t.useBatch = g_batch;
  }
  // Passe que não testa profundidade nem limpa profundidade (pós-processo de tela cheia com o Z do jogo ligado):
  // sai sem o anexo de profundidade — nada de carregar/gravar o Z da memória à toa. NXGL_KEEP_DEPTH=1 desliga.
  static const bool keepDepth = Env("NXGL_KEEP_DEPTH");
  if (depth && !keepDepth && !P.depthGeneral && P.depthLoad != VK_ATTACHMENT_LOAD_OP_CLEAR) {
    bool uses = false;
    for (const Op& o : P.ops) if (o.draw ? o.d.key.depthTest : (o.c.n == 2 || o.c.att[0].aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT)) { uses = true; break; }
    if (!uses && color) { depth = nullptr; ++g_stats.depthElided; }
  }
  // NXGL_DROP_PASS=i,j: passe inteiro fora (carga, gravação e desenhos) — medida por subtração.
  static const std::vector<int> dropPasses = [] { std::vector<int> v; if (const char* e = std::getenv("NXGL_DROP_PASS")) for (const char* p = e; *p;) { v.push_back(std::atoi(p)); while (*p && *p != ',') ++p; if (*p) ++p; } return v; }();
  if (!dropPasses.empty() && std::find(dropPasses.begin(), dropPasses.end(), int(g_passInFrame)) != dropPasses.end()) { ++g_passInFrame; P.ops.clear(); P.sampled.clear(); return; }
  const DrawOp* previousPipeline = nullptr;
  for (Op& o : P.ops) if (o.draw) {
    if (!depth) o.d.key.depth = VK_FORMAT_UNDEFINED;
    o.d.pipe = previousPipeline && PipelineEqual{}(previousPipeline->key,o.d.key)
             ? previousPipeline->pipe : GetPipeline(*o.d.prog,o.d.key);
    previousPipeline = &o.d;
  }
  // Primeiro desenho do passe cobre o alvo inteiro, opaco (sem mistura, máscara cheia, sem teste de profundidade,
  // viewport e tesoura do alvo todo, quad/triângulo de tela): o conteúdo antigo não precisa ser carregado da memória.
  // NXGL_LOAD_ALWAYS=1 desliga.
  static const bool loadAlways = Env("NXGL_LOAD_ALWAYS");
  if (!loadAlways && P.colorLoad == VK_ATTACHMENT_LOAD_OP_LOAD && !P.ops.empty() && P.ops[0].draw) {
    const DrawOp& d0 = P.ops[0].d;
    const bool fullVp = d0.vp.x <= 0 && d0.vp.y <= 0 && d0.vp.x + d0.vp.width >= float(P.w) && d0.vp.y + d0.vp.height >= float(P.h);
    const bool fullSc = d0.sc.offset.x == 0 && d0.sc.offset.y == 0 && d0.sc.extent.width >= P.w && d0.sc.extent.height >= P.h;
    const bool quad = !d0.indexed && (d0.count == 4 || d0.count == 3 || d0.count == 6);
    if (fullVp && fullSc && quad && !d0.key.blend && d0.key.colorMask == 0xF && !d0.key.depthTest && d0.key.cull == VK_CULL_MODE_NONE) {
      P.colorLoad = VK_ATTACHMENT_LOAD_OP_DONT_CARE; ++g_stats.loadsElided;
    }
  }
  // anexos
  VkAttachmentLoadOp cl = P.colorLoad, dl = P.depthLoad;
  if (color) {
    Realize(*color);
    if (cl == VK_ATTACHMENT_LOAD_OP_LOAD && (!color->hasContent || color->discarded)) cl = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    const VkImageLayout want = P.colorGeneral ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (cl == VK_ATTACHMENT_LOAD_OP_LOAD) { if (color->layout != want) Barrier(cb, *color, want); }
    else color->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    color->hasContent = true; color->discarded = false; color->useBatch = g_batch; ++color->version;
  }
  if (depth) {
    Realize(*depth);
    if (dl == VK_ATTACHMENT_LOAD_OP_LOAD && (!depth->hasContent || depth->discarded)) dl = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    const VkImageLayout want = P.depthGeneral ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (dl == VK_ATTACHMENT_LOAD_OP_LOAD) { if (depth->layout != want) Barrier(cb, *depth, want); }
    else depth->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth->hasContent = !P.depthDiscard; depth->discarded = P.depthDiscard; depth->useBatch = g_batch;
  }
  VkAttachmentStoreOp ds = P.depthDiscard ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
  VkFormat cf = color ? color->fmt : VK_FORMAT_UNDEFINED, df = depth ? depth->fmt : VK_FORMAT_UNDEFINED;
  VkRenderPass rp = GetRenderPass(cf, df, cl, dl, ds, P.colorGeneral, P.depthGeneral);
  if (std::getenv("NXGL_PASS_INFO")) { static uint64_t n = 0; if (++n > 200 && n < 260) std::fprintf(stderr, "[nxgl-passe-info] #%u %ux%u cor fmt %d carga %d | prof fmt %d carga %d grava %d | desenhos %zu geral %d/%d\n", g_passInFrame, P.w, P.h, int(cf), int(cl), int(df), int(dl), int(ds), P.ops.size(), int(P.colorGeneral), int(P.depthGeneral)); }
  VkRenderPass compat = GetRenderPass(cf, df, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE);
  VkImageView views[2]; uint32_t nv = 0;
  if (color) views[nv++] = LevelView(*color, P.colorLevel);
  if (depth) views[nv++] = LevelView(*depth, 0);
  uint64_t fk = Fnv(views, sizeof(VkImageView) * nv); fk = Fnv(&P.w, 4, fk); fk = Fnv(&P.h, 4, fk); fk = Fnv(&compat, sizeof compat, fk);
  VkFramebuffer fb;
  auto fit = g_framebuffers.find(fk);
  if (fit != g_framebuffers.end()) fb = fit->second;
  else {
    VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    ci.renderPass = compat; ci.attachmentCount = nv; ci.pAttachments = views; ci.width = P.w; ci.height = P.h; ci.layers = 1;
    VKCHECK(vkCreateFramebuffer(V.dev, &ci, nullptr, &fb));
    g_framebuffers[fk] = fb;
    if (color) color->fbKeys.push_back(fk);
    if (depth) depth->fbKeys.push_back(fk);
  }
  VkClearValue cvs[2]; uint32_t nc = 0;
  if (color) cvs[nc++] = P.cc;
  if (depth) cvs[nc++] = P.dc;
  VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  bi.renderPass = rp; bi.framebuffer = fb; bi.renderArea = {{0, 0}, {P.w, P.h}}; bi.clearValueCount = nc; bi.pClearValues = cvs;
  vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
  ++g_stats.passes;
  VkPipeline lastPipe = VK_NULL_HANDLE; VkDescriptorSet lastTex = VK_NULL_HANDLE; uint32_t lastOff[2] = {~0u, ~0u};
  VkPipelineLayout lastLayout = VK_NULL_HANDLE;
  VkViewport lastVp{-1, -1, -1, -1, -1, -1}; VkRect2D lastSc{{-1, -1}, {0, 0}};
  VkDescriptorSet ubo = Cur().uboSet;
  // NXGL_SKIP_PASS=i,j,...: desenhos dos passes i, j (índice no quadro) não são enviados (medida por subtração)
  static std::vector<int> skipPasses = [] { std::vector<int> v; if (const char* e = std::getenv("NXGL_SKIP_PASS")) for (const char* p = e; *p;) { v.push_back(std::atoi(p)); while (*p && *p != ',') ++p; if (*p) ++p; } return v; }();
  const bool skipThis = !skipPasses.empty() && std::find(skipPasses.begin(), skipPasses.end(), int(g_passInFrame)) != skipPasses.end();
  if (const char* pd = std::getenv("NXGL_PASS_DUMP")) if (std::atoi(pd) == int(g_passInFrame)) {  // diagnóstico: desenhos do passe
    static int n = 0;
    if (n++ == 10) for (const Op& o : P.ops) if (o.draw) std::fprintf(stderr, "[nxgl-passe %u] prog %u %s %u vtx/idx, vp %.0fx%.0f, mistura %d cor %X z %d/%d/%d cull %d pre %d\n", g_passInFrame, o.d.key.prog, o.d.indexed ? "idx" : "vtx", o.d.count, o.d.vp.width, o.d.vp.height, int(o.d.key.blend), o.d.key.colorMask, o.d.key.depthTest, o.d.key.depthWrite, o.d.key.depthFunc, o.d.key.cull, o.d.key.pad >> 4);
  }
  ++g_passInFrame;
  for (const Op& op : P.ops) {
    if (skipThis) break;
    if (!op.draw) { vkCmdClearAttachments(cb, op.c.n, op.c.att, 1, &op.c.rect); continue; }
    const DrawOp& d = op.d;
    if (!d.pipe) continue;
    if (d.pipe != lastPipe) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe); lastPipe = d.pipe; }
    if (std::memcmp(&d.vp, &lastVp, sizeof lastVp)) { vkCmdSetViewport(cb, 0, 1, &d.vp); lastVp = d.vp; }
    if (std::memcmp(&d.sc, &lastSc, sizeof lastSc)) { vkCmdSetScissor(cb, 0, 1, &d.sc); lastSc = d.sc; }
    if (d.layout != lastLayout || d.uboOff[0] != lastOff[0] || d.uboOff[1] != lastOff[1]) {
      vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.layout, 0, 1, &ubo, 2, d.uboOff);
      lastOff[0] = d.uboOff[0]; lastOff[1] = d.uboOff[1];
      if (d.layout != lastLayout) lastTex = VK_NULL_HANDLE;
      lastLayout = d.layout;
    }
    if (d.texSet && d.texSet != lastTex) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.layout, 1, 1, &d.texSet, 0, nullptr); lastTex = d.texSet; }
    if (d.nvb) vkCmdBindVertexBuffers(cb, 0, d.nvb, d.vb, d.vbo);
    Slot& sq = Cur();
    const bool stat = sq.stats && sq.statCount < 4096;
    if (stat) vkCmdBeginQuery(cb, sq.stats, sq.statCount, 0);
    const bool occ = d.covTag >= 0 && sq.occ && sq.occCount < kMaxOcc;
    if (occ) vkCmdBeginQuery(cb, sq.occ, sq.occCount, g_occPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
    if (d.indexed) { vkCmdBindIndexBuffer(cb, d.ib, d.ibo, d.itype); vkCmdDrawIndexed(cb, d.count, 1, 0, 0, 0); }
    else vkCmdDraw(cb, d.count, 1, d.first, 0);
    if (stat) { vkCmdEndQuery(cb, sq.stats, sq.statCount); sq.statProg.push_back(d.key.prog); ++sq.statCount; }
    if (occ) { vkCmdEndQuery(cb, sq.occ, sq.occCount); sq.occTag.push_back(d.covTag); ++sq.occCount; }
    ++g_stats.draws;
  }
  // NXGL_VIS_PROBE=1 (diagnóstico): pixels visíveis de cada desenho do passe grande, reenviado com Z IGUAL no fim.
  static const bool visProbe = Env("NXGL_VIS_PROBE");
  if (visProbe && P.ops.size() > 150 && depth && Cur().occ) {
    static int rounds = 0;
    Slot& sq = Cur();
    if (++rounds >= 6 && rounds < 9) {
      g_visIdx.clear(); g_visBase = sq.occCount;
      for (const Op& op : P.ops) {
        if (!op.draw || op.d.key.blend || !op.d.key.depthWrite || sq.occCount >= kMaxOcc) continue;
        DrawOp d = op.d; d.key.colorMask = 0; d.key.depthWrite = 0; d.key.depthFunc = uint8_t(GL_EQUAL - GL_NEVER);
        VkPipeline pipe = GetPipeline(*d.prog, d.key);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdSetViewport(cb, 0, 1, &d.vp); vkCmdSetScissor(cb, 0, 1, &d.sc);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.layout, 0, 1, &ubo, 2, d.uboOff);
        if (d.texSet) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.layout, 1, 1, &d.texSet, 0, nullptr);
        if (d.nvb) vkCmdBindVertexBuffers(cb, 0, d.nvb, d.vb, d.vbo);
        vkCmdBeginQuery(cb, sq.occ, sq.occCount, g_occPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
        if (d.indexed) { vkCmdBindIndexBuffer(cb, d.ib, d.ibo, d.itype); vkCmdDrawIndexed(cb, d.count, 1, 0, 0, 0); } else vkCmdDraw(cb, d.count, 1, d.first, 0);
        vkCmdEndQuery(cb, sq.occ, sq.occCount); sq.occTag.push_back(int16_t(-1000)); ++sq.occCount; g_visIdx.push_back(d.count);
      }
      lastPipe = VK_NULL_HANDLE;
    }
  }
  vkCmdEndRenderPass(cb);
  if (GpuProfile() && Cur().queries && Cur().queryCount < kMaxQueries) {
    Slot& sl = Cur();
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, sl.queries, sl.queryCount);
    uint32_t nd = 0, prog = 0; for (const Op& o : P.ops) { nd += o.draw; if (o.draw && !prog) prog = o.d.key.prog; }
    sl.passInfo.push_back({P.w, P.h, nd, cl == VK_ATTACHMENT_LOAD_OP_CLEAR, dl == VK_ATTACHMENT_LOAD_OP_CLEAR, depth != nullptr, sl.queryCount, prog});
    ++sl.queryCount;
  }
  if (color) color->layout = P.colorGeneral ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  if (depth) depth->layout = P.depthGeneral ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  P.ops.clear(); P.sampled.clear();
}

// Garante passe aberto para o FBO ligado.
void EnsurePass() {
  GFbo* f = nullptr;
  if (S.fbo) { auto it = g_fbos.find(S.fbo); if (it != g_fbos.end()) f = &it->second; }
  GLuint color = f ? f->color : kBackbuffer, depthId = f ? f->depth : 0;
  uint32_t level = f ? uint32_t(f->colorLevel) : 0;
  if (P.open && P.colorTex == color && P.depthTex == depthId && P.colorLevel == level) return;
  FlushPass();
  P = Pass{};
  P.open = true; P.colorTex = color; P.depthTex = depthId; P.colorLevel = level;
  GTex* c = color ? &g_texs[color] : nullptr;
  GTex* d = depthId ? &g_texs[depthId] : nullptr;
  if (c) { Realize(*c); P.w = std::max(1u, c->w >> level); P.h = std::max(1u, c->h >> level); }
  else if (d) { Realize(*d); P.w = d->w; P.h = d->h; }
  if (d) Realize(*d);
  if (c && d) { P.w = std::min(P.w, d->w); P.h = std::min(P.h, d->h); }
}

VkRect2D FullOrScissor() {
  VkRect2D r{{0, 0}, {P.w, P.h}};
  if (S.scissorTest) {
    int x0 = std::max(0, S.sc[0]), y0 = std::max(0, S.sc[1]);
    int x1 = std::min(int(P.w), S.sc[0] + S.sc[2]), y1 = std::min(int(P.h), S.sc[1] + S.sc[3]);
    r = {{x0, y0}, {uint32_t(std::max(0, x1 - x0)), uint32_t(std::max(0, y1 - y0))}};
  }
  return r;
}

// ------------------------------------------------------------------------------------------------ desenho
void Draw(GLenum mode, uint32_t count, bool indexed, GLenum itype, uintptr_t indexOffset, uint32_t first) {
  if (!count) return;
  auto pit = g_progs.find(S.program);
  if (pit == g_progs.end() || !pit->second.linked) return;
  GProg& p = pit->second;
  // NXGL_SKIP_PROG=a,b,...: desenhos desses programas não são enviados (medida por subtração, por programa)
  static std::vector<uint32_t> skipProg = [] { std::vector<uint32_t> v; if (const char* e = std::getenv("NXGL_SKIP_PROG")) for (const char* q = e; *q;) { v.push_back(uint32_t(std::atoi(q))); while (*q && *q != ',') ++q; if (*q) ++q; } return v; }();
  if (!skipProg.empty() && std::find(skipProg.begin(), skipProg.end(), p.id) != skipProg.end()) return;
  EnsurePass();
  BeginRecording();
  GTex* color = P.colorTex ? &g_texs[P.colorTex] : nullptr;
  GTex* depth = P.depthTex ? &g_texs[P.depthTex] : nullptr;
  PipeKey key{};
  key.prog = p.id;
  key.pad = p.alphaFunc;
  key.topo = uint8_t(mode == GL_TRIANGLE_STRIP ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : mode == GL_TRIANGLE_FAN ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN :
                     mode == GL_LINES ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : mode == GL_LINE_STRIP ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP :
                     mode == GL_POINTS ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
  key.blend = S.blend;
  if (S.blend) { key.srcRGB = BF(S.srcRGB); key.dstRGB = BF(S.dstRGB); key.srcA = BF(S.srcA); key.dstA = BF(S.dstA); key.eqRGB = BO(S.eqRGB); key.eqA = BO(S.eqA); }
  key.colorMask = S.colorMask;
  key.depthTest = depth && S.depthTest; key.depthWrite = S.depthMask; key.depthFunc = uint8_t(S.depthFunc - GL_NEVER);
  key.cull = S.cull ? uint8_t(S.cullFace == GL_FRONT ? VK_CULL_MODE_FRONT_BIT : S.cullFace == GL_BACK ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_AND_BACK) : uint8_t(VK_CULL_MODE_NONE);
  static bool flipFront = !Env("NXGL_FRONTFACE_KEEP");
  bool ccw = S.frontFace == GL_CCW;
  if (flipFront) ccw = !ccw;
  key.front = uint8_t(ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
  key.color = color ? color->fmt : VK_FORMAT_UNDEFINED;
  key.depth = depth ? depth->fmt : VK_FORMAT_UNDEFINED;
  DrawOp d{};
  d.covTag = g_covTag;
  for (uint32_t loc = 0; loc < 16; ++loc) {
    if (!(p.inputMask & (1u << loc))) continue;
    const Attrib& a = S.attribs[loc];
    auto& ka = key.attr[key.nattr];
    ka.loc = uint8_t(loc);
    GBuf* b = nullptr;
    if (a.enabled && a.buffer) { auto it = g_bufs.find(a.buffer); if (it != g_bufs.end() && it->second.vk) b = &it->second; }
    if (b) {
      if (!b->own && b->ringBatchFrame != g_frameSerial) {
        // pedaço do anel de outro quadro: copia para o anel atual (o antigo ainda vale até o slot voltar)
        auto na = StreamAlloc(b->size); std::memcpy(na.ptr, b->ptr, b->size);
        b->vk = na.buf; b->off = na.off; b->ptr = na.ptr; b->ringBatchFrame = g_frameSerial;
      }
      ka.fmt = AttribFormat(a);
      ka.stride = uint16_t(a.stride ? a.stride : AttribBytes(a));
      d.vb[key.nattr] = b->vk; d.vbo[key.nattr] = b->off + a.offset;
      b->useBatch = g_batch;
    } else {
      ka.fmt = VK_FORMAT_R32G32B32A32_SFLOAT; ka.stride = 0; ka.dummy = 1;
      d.vb[key.nattr] = g_dummyVb; d.vbo[key.nattr] = 0;
    }
    ++key.nattr;
  }
  d.nvb = key.nattr;
  d.key = key; d.prog = &p; d.pipe = VK_NULL_HANDLE;
  d.layout = p.layout;
  // uniformes: anel por quadro, só quando mudaram (ou quadro novo)
  Slot& s = Cur();
  VkDeviceSize ua = std::max<VkDeviceSize>(V.props.limits.minUniformBufferOffsetAlignment, 16);
  for (int st = 0; st < 2; ++st) {
    if (p.dirty[st] || p.lastOffFrame != g_frameSerial || p.lastOff[st] == ~VkDeviceSize(0)) {
      size_t n = p.ubo[st].size();
      VkDeviceSize at = (s.uniform.head + ua - 1) & ~(ua - 1);
      if (at + 16384 > s.uniform.size) { static int w = 0; if (w++ < 3) std::fprintf(stderr, "[nxgl] anel de uniformes cheio\n"); at = 0; }
      s.uniform.head = at + std::max<size_t>(n, 16);
      if (n) std::memcpy(s.uniform.map + at, p.ubo[st].data(), n);
      g_stats.uniformBytes += n;
      p.lastOff[st] = at; p.dirty[st] = false;
    }
    d.uboOff[st] = uint32_t(p.lastOff[st]);
  }
  p.lastOffFrame = g_frameSerial;
  // texturas
  if (p.texLayout && !p.samplers.empty()) {
    static const bool materialAudit = Env("NIER_MATERIAL_AUDIT");
    VkDescriptorImageInfo ii[64]; uint32_t ni = 0;
    uint64_t h = Fnv(&p.texLayout, sizeof p.texLayout);
    for (const auto& sb : p.samplers) {
      GLuint id = S.tex[std::clamp(sb.unit, 0, 31)];
      auto it = g_texs.find(id);
      GTex* t = (it != g_texs.end() && it->second.w) ? &it->second : &g_texs[g_whiteTex];
      if (!t->img) Realize(*t);
      if (!t->img) t = &g_texs[g_whiteTex];
      GLuint used = t == &g_texs[g_whiteTex] ? g_whiteTex : id;
      if (materialAudit && used == g_whiteTex) {
        static std::set<std::array<uint32_t, 3>> seen;
        if (seen.insert({p.id, sb.binding, id}).second)
          std::fprintf(stderr, "[nier-material] branco Vulkan programa=%u quadro=%llu binding=%u unidade=%d textura=%u\n",
                       p.id, static_cast<unsigned long long>(g_frameSerial), sb.binding, sb.unit, id);
      }
      if (std::find(P.sampled.begin(), P.sampled.end(), used) == P.sampled.end()) P.sampled.push_back(used);
      VkImageLayout lay = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      if (used == P.colorTex) { P.colorGeneral = true; lay = VK_IMAGE_LAYOUT_GENERAL; }
      if (used == P.depthTex) { P.depthGeneral = true; lay = VK_IMAGE_LAYOUT_GENERAL; }
      ii[ni] = {GetSampler(*t), t->view, lay};
      h = Fnv(&ii[ni], sizeof ii[ni], h);
      ++ni;
    }
    auto ci = s.setCache.find(h);
    if (ci != s.setCache.end()) d.texSet = ci->second;
    else {
      VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      ai.descriptorPool = s.dpool; ai.descriptorSetCount = 1; ai.pSetLayouts = &p.texLayout;
      if (vkAllocateDescriptorSets(V.dev, &ai, &d.texSet) != VK_SUCCESS) { static int w = 0; if (w++ < 3) std::fprintf(stderr, "[nxgl] pool de descritores esgotado\n"); return; }
      VkWriteDescriptorSet w[64]{};
      for (uint32_t i = 0; i < ni; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = d.texSet; w[i].dstBinding = p.samplers[i].binding;
        w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
      }
      vkUpdateDescriptorSets(V.dev, ni, w, 0, nullptr);
      s.setCache[h] = d.texSet;
      ++g_stats.descriptorSets;
    }
  }
  // índices
  d.indexed = indexed; d.count = count; d.first = first;
  if (indexed) {
    auto it = g_bufs.find(S.elementBuffer);
    if (it == g_bufs.end() || !it->second.vk) return;
    GBuf& b = it->second;
    if (!b.own && b.ringBatchFrame != g_frameSerial) { auto na = StreamAlloc(b.size); std::memcpy(na.ptr, b.ptr, b.size); b.vk = na.buf; b.off = na.off; b.ptr = na.ptr; b.ringBatchFrame = g_frameSerial; }
    d.ib = b.vk; d.ibo = b.off + indexOffset; d.itype = itype == GL_UNSIGNED_INT ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
    b.useBatch = g_batch;
  }
  d.vp = {float(S.vp[0]), float(S.vp[1]), float(S.vp[2]), float(S.vp[3]), S.depthN, S.depthF};
  d.sc = FullOrScissor();
  if (!d.sc.extent.width || !d.sc.extent.height) return;
  Op op{}; op.draw = true; op.d = d;
  // Pré-passe por desenho: PS caro com discard perde o descarte de pixel escondido (Z gravado tarde, sem FPK) e
  // sombreia toda a sobreposição do próprio modelo. 1º só Z com o PS do recorte; 2º cor com Z IGUAL, sem gravar Z
  // e sem discard: o PS caro roda uma vez por pixel visível.
  if (p.modPre && key.depthTest && key.depthWrite && !key.blend && key.colorMask && depth &&
      (S.depthFunc == GL_LESS || S.depthFunc == GL_LEQUAL) && (!p.alphaBlock || p.alphaFunc == 7)) {
    static const int force = std::getenv("NXGL_PREPASS_FORCE") ? std::atoi(std::getenv("NXGL_PREPASS_FORCE")) : -1;  // 1 sempre, 0 nunca
    const uint64_t pk = (uint64_t(p.id) << 32) | count;
    PreStat& ps = g_pre[pk];
    const bool probe = force < 0 && s.occ && g_occPrecise && ((pk * 0x9E3779B97F4A7C15ull >> 40) + g_frameSerial) % (ps.stable >= 3 ? 128 : 16) == 0;  // decisão firme: sonda rara
    int16_t tag = -1;
    if (probe) {
      size_t i = 0; for (; i < s.preKeys.size(); ++i) if (s.preKeys[i].key == pk) break;
      if (i == s.preKeys.size() && i < 120) s.preKeys.push_back({pk, 0, 0, p.preRatio});
      if (i < s.preKeys.size()) { ++s.preKeys[i].draws; s.preKeys[i].indices += count; tag = int16_t(16 + 2 * i); }
    }
    const bool on = force >= 0 ? force == 1 : ps.on;
    Op pre = op;  // só Z, PS do recorte
    pre.d.key.colorMask = 0; pre.d.key.pad = uint8_t((key.pad & 15) | 0x10); pre.d.covTag = -1;
    if (on) {
      pre.d.covTag = tag;
      P.ops.push_back(pre);
      op.d.key.depthWrite = 0; op.d.key.depthFunc = uint8_t(GL_EQUAL - GL_NEVER); op.d.key.pad = uint8_t((key.pad & 15) | 0x20);
      op.d.covTag = tag >= 0 ? int16_t(tag + 1) : int16_t(-1);
      ++g_stats.prepassDraws;
      P.ops.push_back(op);
    } else {
      op.d.covTag = tag;
      P.ops.push_back(op);
      if (tag >= 0) {  // sonda: conta os visíveis depois do desenho normal (Z IGUAL, sem cor nem Z)
        pre.d.key.depthWrite = 0; pre.d.key.depthFunc = uint8_t(GL_EQUAL - GL_NEVER); pre.d.covTag = int16_t(tag + 1);
        P.ops.push_back(pre);
      }
    }
    return;
  }
  P.ops.push_back(op);
}

void WriteUniform(GLint location, const float* f, const int* iv, uint32_t comps, uint32_t count) {
  auto pit = g_progs.find(S.program);
  if (pit == g_progs.end() || location < 0) return;
  GProg& p = pit->second;
  uint32_t idx = uint32_t(location) >> 12, elem = uint32_t(location) & 0xFFF;
  if (idx >= p.locs.size()) return;
  LocEntry& e = p.locs[idx];
  if (e.samplerIdx >= 0) { if (iv) p.samplers[size_t(e.samplerIdx)].unit = iv[0]; return; }
  if (iv && count == 1 && e.name == "alphaFunc") p.alphaFunc = uint8_t(iv[0] >= 0 && iv[0] <= 7 ? iv[0] : 8);
  for (const auto& r : e.refs) {
    auto& ubo = p.ubo[r.stage];
    if (f && !r.isInt && comps == 4 && r.comps == 4 && elem < r.count) {
      const size_t at = r.offset + size_t(elem) * 16;
      const size_t bytes = size_t(std::min(count, r.count - elem)) * 16;
      if (at <= ubo.size() && bytes <= ubo.size() - at) {
        if (bytes) std::memcpy(ubo.data() + at, f, bytes);
        p.dirty[r.stage] = true;
        continue;
      }
    }
    for (uint32_t k = 0; k < count && elem + k < r.count; ++k) {
      uint32_t at = r.offset + (elem + k) * 16;
      if (r.count == 1) at = r.offset;
      for (uint32_t c = 0; c < comps && c < 4; ++c) {
        if (at + 4 * c + 4 > ubo.size()) break;
        if (r.isInt) { int32_t v = iv ? iv[k * comps + c] : int32_t(f[k * comps + c]); std::memcpy(&ubo[at + 4 * c], &v, 4); }
        else { float v = f ? f[k * comps + c] : float(iv[k * comps + c]); std::memcpy(&ubo[at + 4 * c], &v, 4); }
      }
    }
    p.dirty[r.stage] = true;
  }
}

std::string g_strRenderer, g_strExtensions, g_strVersion;
uint32_t g_presentW = 1280, g_presentH = 720;

void InitDevice() {
  if (V.ready) return;
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "NieR nxgl"; app.apiVersion = VK_API_VERSION_1_1;
  const bool wantDisplay = nxgl::display::Wanted();
  if (wantDisplay) nxgl::display::Acquire();  // DRM master antes do driver Vulkan abrir o card0
  std::vector<const char*> layers, exts;
  bool validate = Env("NXGL_VALIDATE");
  if (validate) { layers.push_back("VK_LAYER_KHRONOS_validation"); exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME); }
  VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ii.pApplicationInfo = &app; ii.enabledLayerCount = uint32_t(layers.size()); ii.ppEnabledLayerNames = layers.data();
  ii.enabledExtensionCount = uint32_t(exts.size()); ii.ppEnabledExtensionNames = exts.data();
  if (vkCreateInstance(&ii, nullptr, &V.inst) != VK_SUCCESS) {
    if (validate) { ii.enabledLayerCount = 0; ii.enabledExtensionCount = 0; validate = false; }
    VKCHECK(vkCreateInstance(&ii, nullptr, &V.inst));
  }
  if (validate) {
    auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(V.inst, "vkCreateDebugUtilsMessengerEXT"));
    VkDebugUtilsMessengerCreateInfoEXT mi{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    mi.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* d, void*) -> VkBool32 {
      static int n = 0; if (n++ < 200) std::fprintf(stderr, "[nxgl-val] %s\n", d->pMessage); return VK_FALSE; };
    if (create) create(V.inst, &mi, nullptr, &V.messenger);
  }
  uint32_t n = 0; vkEnumeratePhysicalDevices(V.inst, &n, nullptr);
  std::vector<VkPhysicalDevice> devs(n); vkEnumeratePhysicalDevices(V.inst, &n, devs.data());
  int want = std::getenv("NXGL_DEVICE") ? std::atoi(std::getenv("NXGL_DEVICE")) : -1;
  for (uint32_t i = 0; i < n; ++i) {
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(devs[i], &pr);
    std::fprintf(stderr, "[nxgl] dispositivo %u: %s (tipo %d)\n", i, pr.deviceName, int(pr.deviceType));
    if (want == int(i) || (want < 0 && !V.phys && pr.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)) V.phys = devs[i];
  }
  if (!V.phys && n) V.phys = devs[0];
  vkGetPhysicalDeviceProperties(V.phys, &V.props);
  V.name = V.props.deviceName;
  uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.phys, &qn, nullptr);
  std::vector<VkQueueFamilyProperties> qf(qn); vkGetPhysicalDeviceQueueFamilyProperties(V.phys, &qn, qf.data());
  for (uint32_t i = 0; i < qn; ++i) if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { V.qfam = i; break; }
  float prio = 1.0f;
  VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qi.queueFamilyIndex = V.qfam; qi.queueCount = 1; qi.pQueuePriorities = &prio;
  VkPhysicalDeviceFeatures feat{};
  { VkPhysicalDeviceFeatures have{}; vkGetPhysicalDeviceFeatures(V.phys, &have); feat.occlusionQueryPrecise = have.occlusionQueryPrecise; g_occPrecise = have.occlusionQueryPrecise; }
  if (Env("NXGL_PIPESTATS")) { VkPhysicalDeviceFeatures have{}; vkGetPhysicalDeviceFeatures(V.phys, &have); feat.pipelineStatisticsQuery = have.pipelineStatisticsQuery; g_pipeStatsOn = have.pipelineStatisticsQuery; }
  VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.pEnabledFeatures = &feat;
  uint32_t nde = 0; const char* const* de = wantDisplay ? nxgl::display::DeviceExtensions(nde) : nullptr;
  di.enabledExtensionCount = nde; di.ppEnabledExtensionNames = de;
  VKCHECK(vkCreateDevice(V.phys, &di, nullptr, &V.dev));
  vkGetDeviceQueue(V.dev, V.qfam, 0, &V.queue);
  // tamanho do quadro apresentado: na Mali 640x360 (o plano da tela amplia para a TV sem custo de GPU); no PC 1280x720
  {
    const bool maliDev = V.name.find("Mali") != std::string::npos;
    g_presentW = std::getenv("NXGL_PRESENT_W") ? uint32_t(std::atoi(std::getenv("NXGL_PRESENT_W"))) : maliDev ? 640 : 1280;
    g_presentH = std::getenv("NXGL_PRESENT_H") ? uint32_t(std::atoi(std::getenv("NXGL_PRESENT_H"))) : maliDev ? 360 : 720;
  }
  if (wantDisplay && !nxgl::display::Create(V.phys, V.dev, V.queue, g_presentW, g_presentH)) std::fprintf(stderr, "[nxgl] ponte de tela indisponível: sem imagem na TV\n");
  VmaAllocatorCreateInfo ai{};
  ai.physicalDevice = V.phys; ai.device = V.dev; ai.instance = V.inst; ai.vulkanApiVersion = VK_API_VERSION_1_1;
  ai.preferredLargeHeapBlockSize = 8ull << 20;  // Aquário: blocos de 8 MB (o padrão de 256 MB comprometia tudo)
  VKCHECK(vmaCreateAllocator(&ai, &V.vma));
  // NXGL_PIPELINE_CACHE=<arquivo>: pipelines do driver guardadas entre execuções (sem compilar de novo no meio do
  // jogo); o driver recusa sozinho um arquivo de outra versão/aparelho (cabeçalho com UUID).
  VkPipelineCacheCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  std::vector<uint8_t> cacheData;
  if (const char* pc = std::getenv("NXGL_PIPELINE_CACHE")) {
    if (FILE* f = std::fopen(pc, "rb")) { std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
      if (n > 32) { cacheData.resize(size_t(n)); if (std::fread(cacheData.data(), 1, size_t(n), f) != size_t(n)) cacheData.clear(); } std::fclose(f); }
    pci.initialDataSize = cacheData.size(); pci.pInitialData = cacheData.empty() ? nullptr : cacheData.data();
  }
  if (vkCreatePipelineCache(V.dev, &pci, nullptr, &V.pcache) != VK_SUCCESS) { cacheData.clear(); pci.initialDataSize = 0; pci.pInitialData = nullptr; VKCHECK(vkCreatePipelineCache(V.dev, &pci, nullptr, &V.pcache)); }
  if (!cacheData.empty()) std::fprintf(stderr, "[nxgl] cache de pipelines carregado (%zu KB)\n", cacheData.size() / 1024);
  if (const char* path = std::getenv("NXGL_PIPELINE_CACHE"))
    g_pipelineFile.start(path, std::move(cacheData));
  V.depthFormat = PickDepthFormat();
  V.depthAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
  if (V.depthFormat == VK_FORMAT_D24_UNORM_S8_UINT) V.depthAspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
  // conjunto 0: uniformes dinâmicos VS/PS
  VkDescriptorSetLayoutBinding ub[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
                                        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  lci.bindingCount = 2; lci.pBindings = ub;
  VKCHECK(vkCreateDescriptorSetLayout(V.dev, &lci, nullptr, &g_uboLayout));
  for (auto& s : g_slots) {
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = V.qfam; cpi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VKCHECK(vkCreateCommandPool(V.dev, &cpi, nullptr, &s.pool));
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = s.pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = 2;
    VkCommandBuffer cbs[2]; VKCHECK(vkAllocateCommandBuffers(V.dev, &cai, cbs)); s.pre = cbs[0]; s.main = cbs[1];
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VKCHECK(vkCreateFence(V.dev, &fi, nullptr, &s.fence));
    if (g_pipeStatsOn) {
      VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS; qi.queryCount = 4096;
      qi.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT | VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
      VKCHECK(vkCreateQueryPool(V.dev, &qi, nullptr, &s.stats));
    }
    {
      VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_OCCLUSION; qi.queryCount = kMaxOcc;
      if (vkCreateQueryPool(V.dev, &qi, nullptr, &s.occ) != VK_SUCCESS) s.occ = VK_NULL_HANDLE;
    }
    if (GpuProfile()) {
      VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kMaxQueries;
      VKCHECK(vkCreateQueryPool(V.dev, &qi, nullptr, &s.queries));
    }
    CreateRing(s.stream, 48ull << 20, kStreamUsage);
    CreateRing(s.uniform, 8ull << 20, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768}};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 8192; dpi.poolSizeCount = 2; dpi.pPoolSizes = ps;
    VKCHECK(vkCreateDescriptorPool(V.dev, &dpi, nullptr, &s.dpool));
    ResetSlot(s);
  }
  {  // atributo desligado: (0,0,0,1) com passo 0
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = 16; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    VmaAllocationCreateInfo aci{}; aci.usage = VMA_MEMORY_USAGE_AUTO; aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo inf{}; VKCHECK(vmaCreateBuffer(V.vma, &bi, &aci, &g_dummyVb, &g_dummyAlloc, &inf));
    const float v[4] = {0, 0, 0, 1}; std::memcpy(inf.pMappedData, v, 16);
  }
  if (const char* c = std::getenv("NXGL_SPIRV_CACHE")) { g_spirvCacheDir = c; PreloadSpirv(); }
  LoadShaderOverrides();
  bool mali = V.name.find("Mali") != std::string::npos;
  g_strRenderer = "nxgl Vulkan: " + V.name + (mali ? "" : "");
  g_strVersion = "OpenGL ES 2.0 nxgl-vk";
  g_strExtensions = "GL_OES_depth24 GL_OES_depth_texture GL_EXT_discard_framebuffer GL_OES_vertex_half_float GL_OES_packed_depth_stencil";
  std::fprintf(stderr, "[nxgl] Vulkan pronto: %s, API %u.%u, profundidade fmt %d, alinhamento UBO %llu\n", V.name.c_str(),
               VK_VERSION_MAJOR(V.props.apiVersion), VK_VERSION_MINOR(V.props.apiVersion), int(V.depthFormat),
               (unsigned long long)V.props.limits.minUniformBufferOffsetAlignment);
  StartWatchdog();
  PrepareKnownPipelines();
  V.ready = true;
  // textura branca 1x1 (amostrador sem textura)
  g_whiteTex = g_nextName++;
  GTex& wt = g_texs[g_whiteTex];
  wt.w = wt.h = 1; wt.fmt = VK_FORMAT_R8G8B8A8_UNORM; wt.pending = {{255, 255, 255, 255}}; wt.pendingDims = {{1, 1}};
  BeginRecording();
}

}  // namespace

// ---------------------------------------------------------------------------------------- gama do Xenos pré-decodificada
// Textura lida com gama (sinal de canal 3 no fetch): em vez da conta por leitura no shader (nx_pwl_gamma), uma cópia
// RGBA16 já em linear, gerada na GPU uma vez (e de novo só quando a origem muda). O filtro passa a ser depois da gama,
// como no hardware do Xenos.
namespace gamma {
struct Derived { GLuint id = 0; uint64_t srcVersion = 0; uint32_t mask = 0; };
std::map<std::pair<GLuint, uint32_t>, Derived> g_cache;
VkPipeline g_pipe = VK_NULL_HANDLE; VkPipelineLayout g_layout = VK_NULL_HANDLE; VkDescriptorSetLayout g_dsl = VK_NULL_HANDLE;
VkRenderPass g_rp = VK_NULL_HANDLE; VkFormat g_fmt = VK_FORMAT_R16G16B16A16_UNORM; VkSampler g_nearest = VK_NULL_HANDLE;
VkDescriptorPool g_pool = VK_NULL_HANDLE;
bool g_ok = false, g_tried = false;

bool Init() {
  if (g_tried) return g_ok;
  g_tried = true;
  VkFormatProperties fp{}; vkGetPhysicalDeviceFormatProperties(V.phys, g_fmt, &fp);
  auto need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
  if ((fp.optimalTilingFeatures & need) != need) { g_fmt = VK_FORMAT_R16G16B16A16_SFLOAT; vkGetPhysicalDeviceFormatProperties(V.phys, g_fmt, &fp); if ((fp.optimalTilingFeatures & need) != need) return false; }
  const char* vs = "#version 310 es\nvoid main(){ vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2)); gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n";
  const char* fs = "#version 310 es\nprecision highp float;\nlayout(set=0,binding=0) uniform highp sampler2D src;\n"
                   "layout(push_constant) uniform M { uint mask; int level; } m;\nlayout(location=0) out vec4 o;\n"
                   "vec4 pwl(vec4 g){g=clamp(g,0.0,1.0);vec4 a=step(vec4(64.0/255.0),g),b=step(vec4(96.0/255.0),g),c=step(vec4(192.0/255.0),g);vec4 p=vec4(1.0)+a+2.0*b+4.0*c;vec4 v=g*(255.0*p)-64.0*a-192.0*b-768.0*c;return (v+floor(v*p*(1.0/1024.0)))*(1.0/1023.0);}\n"
                   "void main(){ vec4 v = texelFetch(src, ivec2(gl_FragCoord.xy), m.level); vec4 l = pwl(v); bvec4 s = bvec4((m.mask & 1u) != 0u, (m.mask & 2u) != 0u, (m.mask & 4u) != 0u, (m.mask & 8u) != 0u); o = vec4(s.x ? l.x : v.x, s.y ? l.y : v.y, s.z ? l.z : v.z, s.w ? l.w : v.w); }\n";
  std::vector<uint32_t> sv, sf; std::string log;
  if (!CompileSpirv(vs, false, sv, log) || !CompileSpirv(fs, true, sf, log)) { std::fprintf(stderr, "[nxgl-gama] shader: %s\n", log.c_str()); return false; }
  VkShaderModule mv, mf;
  VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = sv.size() * 4; ci.pCode = sv.data(); VKCHECK(vkCreateShaderModule(V.dev, &ci, nullptr, &mv));
  ci.codeSize = sf.size() * 4; ci.pCode = sf.data(); VKCHECK(vkCreateShaderModule(V.dev, &ci, nullptr, &mf));
  VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; dli.bindingCount = 1; dli.pBindings = &b;
  VKCHECK(vkCreateDescriptorSetLayout(V.dev, &dli, nullptr, &g_dsl));
  VkPushConstantRange pr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 8};
  VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pli.setLayoutCount = 1; pli.pSetLayouts = &g_dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pr;
  VKCHECK(vkCreatePipelineLayout(V.dev, &pli, nullptr, &g_layout));
  VkAttachmentDescription a{}; a.format = g_fmt; a.samples = VK_SAMPLE_COUNT_1_BIT; a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; a.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkAttachmentReference ar{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sp{}; sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = 1; sp.pColorAttachments = &ar;
  VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
  VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; rpi.attachmentCount = 1; rpi.pAttachments = &a; rpi.subpassCount = 1; rpi.pSubpasses = &sp; rpi.dependencyCount = 1; rpi.pDependencies = &dep;
  VKCHECK(vkCreateRenderPass(V.dev, &rpi, nullptr, &g_rp));
  VkPipelineShaderStageCreateInfo st[2]{};
  st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = mv; st[0].pName = "main";
  st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = mf; st[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vps.viewportCount = 1; vps.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState cba{}; cba.colorWriteMask = 0xF;
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 1; cb.pAttachments = &cba;
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dy.dynamicStateCount = 2; dy.pDynamicStates = dyn;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gp.stageCount = 2; gp.pStages = st; gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vps; gp.pRasterizationState = &rs;
  gp.pMultisampleState = &ms; gp.pColorBlendState = &cb; gp.pDynamicState = &dy; gp.pDepthStencilState = &ds; gp.layout = g_layout; gp.renderPass = g_rp;
  VKCHECK(vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &gp, nullptr, &g_pipe));
  VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
  sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sci.maxLod = 16.0f;
  VKCHECK(vkCreateSampler(V.dev, &sci, nullptr, &g_nearest));
  VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2048};
  VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; dpi.maxSets = 2048; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
  VKCHECK(vkCreateDescriptorPool(V.dev, &dpi, nullptr, &g_pool));
  g_ok = g_pipe != VK_NULL_HANDLE;
  std::fprintf(stderr, "[nxgl-gama] gama do Xenos pré-decodificada na GPU (%s)\n", g_fmt == VK_FORMAT_R16G16B16A16_UNORM ? "RGBA16" : "RGBA16F");
  return g_ok;
}

// Gera (ou refaz) a cópia decodificada. Grava no buffer "pre" quando a origem não foi tocada nesta submissão.
bool Build(GLuint srcId, GTex& src, GLuint dstId, GTex& dst, uint32_t mask) {
  if (!src.img) return false;
  const bool pre = src.useBatch != g_batch && !TexInOpenPass(srcId);
  if (!pre) FlushPass();
  BeginRecording();
  VkCommandBuffer cb = pre ? Cur().pre : Cur().main;
  if (pre) g_preUsed = true;
  if (dst.img && (dst.w != src.w || dst.h != src.h || dst.levels != src.levels)) DestroyTexImage(dst);
  dst.w = src.w; dst.h = src.h; dst.fmt = g_fmt; dst.wantMips = src.levels > 1; dst.needTransfer = true;
  dst.pending.clear(); dst.pendingDims.clear();
  dst.minF = src.minF; dst.magF = src.magF; dst.wrapS = src.wrapS; dst.wrapT = src.wrapT;
  if (!dst.img) {  // imagem com os mesmos níveis da origem, alvo de render + cópia
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = g_fmt; ci.extent = {src.w, src.h, 1}; ci.mipLevels = src.levels; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VKCHECK(vmaCreateImage(V.vma, &ci, &ai, &dst.img, &dst.alloc, nullptr));
    dst.levels = src.levels; dst.transfer = true;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = dst.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = g_fmt;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, dst.levels, 0, 1};
    VKCHECK(vkCreateImageView(V.dev, &vi, nullptr, &dst.view));
    dst.levelViews.assign(dst.levels, VK_NULL_HANDLE);
    dst.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
  if (src.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) Barrier(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  VkDescriptorSet set; VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dai.descriptorPool = g_pool; dai.descriptorSetCount = 1; dai.pSetLayouts = &g_dsl;
  if (vkAllocateDescriptorSets(V.dev, &dai, &set) != VK_SUCCESS) return false;
  Cur().deletions.push_back([set] { VkDescriptorSet s2 = set; vkFreeDescriptorSets(V.dev, g_pool, 1, &s2); });
  VkDescriptorImageInfo ii{g_nearest, src.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = set; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii;
  vkUpdateDescriptorSets(V.dev, 1, &w, 0, nullptr);
  // cada nível decodificado do nível correspondente da origem (sem cópia com redução: na Mali-G31 o blit em RGBA16
  // deixava os níveis menores zerados — personagens com alfa 0 sumiam pelo descarte)
  for (uint32_t l = 0; l < dst.levels; ++l) {
    const uint32_t lw = std::max(1u, src.w >> l), lh = std::max(1u, src.h >> l);
    VkImageView lv = LevelView(dst, l);
    VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; fci.renderPass = g_rp; fci.attachmentCount = 1; fci.pAttachments = &lv; fci.width = lw; fci.height = lh; fci.layers = 1;
    VkFramebuffer fb; VKCHECK(vkCreateFramebuffer(V.dev, &fci, nullptr, &fb));
    Cur().deletions.push_back([fb] { vkDestroyFramebuffer(V.dev, fb, nullptr); });
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; bi.renderPass = g_rp; bi.framebuffer = fb; bi.renderArea = {{0, 0}, {lw, lh}};
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipe);
    VkViewport vp{0, 0, float(lw), float(lh), 0, 1}; VkRect2D sc{{0, 0}, {lw, lh}};
    vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_layout, 0, 1, &set, 0, nullptr);
    const int32_t pc[2] = {int32_t(mask), int32_t(std::min(l, src.levels - 1))};
    vkCmdPushConstants(cb, g_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 8, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRenderPass(cb);
  }
  dst.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;  // o próximo uso transiciona para leitura
  dst.hasContent = true; ++dst.version;
  if (!pre) { src.useBatch = dst.useBatch = g_batch; }
  return true;
}
}  // namespace gamma

namespace nxgl {
double PipelineCreateMs() { return g_pipelineCreateMs; }
uint64_t QueueSubmits() { return g_queueSubmits; }
void SetCoverageTag(int tag) { g_covTag = int16_t(tag >= 0 && tag < 16 ? tag : -1); }
void SetOcclusionId(int id) { g_covTag = int16_t(id >= 0 && id < 30000 ? kOccBase + id : -1); }
void TakeOcclusion(std::vector<std::pair<int, bool>>& out) { out.clear(); out.swap(g_occResults); }
int64_t Coverage(int tag) { return tag >= 0 && tag < 16 ? g_coverage[tag] : -1; }
void SetSwapInterval(int vblanks) { nxgl::display::SetInterval(vblanks); }
bool SupportsNormalRG8() {
  if (!V.ready) return false;
  static const bool available = [] {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(V.phys, VK_FORMAT_R8G8_UNORM, &props);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    return (props.optimalTilingFeatures & required) == required;
  }();
  return available;
}
bool UploadLinearRgb(GLuint texture, unsigned width, unsigned height, std::vector<uint8_t>& rgba, bool mips, const std::vector<nier::xenos::MipPixels>& authored) {
  if (!V.ready || rgba.size() != size_t(width) * height * 4) return false;
  auto supported = [](VkFormat fmt) {
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(V.phys, fmt, &props);
    const auto needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    return (props.optimalTilingFeatures & needed) == needed;
  };
  static const bool has10 = supported(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
  static const bool has16 = supported(VK_FORMAT_R16G16B16A16_UNORM);
  const bool packed = has10 && nier::render::gamma_image::Opaque(rgba) &&
      std::all_of(authored.begin(), authored.end(), [](const auto& level) { return nier::render::gamma_image::Opaque(level.rgba); });
  if (!packed && !has16) return false;
  GTex& t = g_texs.at(texture);
  const VkFormat fmt = packed ? VK_FORMAT_A2B10G10R10_UNORM_PACK32 : VK_FORMAT_R16G16B16A16_UNORM;
  unsigned levels = 1;
  if (!authored.empty()) levels += unsigned(authored.size());
  else if (mips) for (unsigned n = std::max(width, height); n > 1; n >>= 1) ++levels;
  if (t.img && (t.fmt != fmt || t.w != width || t.h != height || t.levels != levels)) {
    if (TexInOpenPass(texture)) FlushPass();
    DestroyTexImage(t);
  }
  t.fmt = fmt; t.w = width; t.h = height; t.wantMips = false;
  t.swz = {VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY};
  if (!t.img) { t.pending.resize(levels); t.pendingDims.resize(levels); }
  std::vector<uint8_t> updated;
  for (unsigned l = 0; l < levels; ++l) {
    auto& bytes = t.img ? updated : t.pending[l];
    const auto& input = (l && !authored.empty()) ? authored[l-1].rgba : rgba;
    nier::render::gamma_image::Encode(input.data(), size_t(width) * height, packed, bytes);
    if (t.img) UploadLevel(t, texture, l, 0, 0, width, height, bytes);
    else t.pendingDims[l] = {width, height};
    if (l + 1 < levels) {
      if (authored.empty()) nier::render::gamma_image::Downsample(rgba.data(), width, height);
      width = std::max(1u, width/2); height = std::max(1u, height/2);
    }
  }
  return true;
}

GLuint GammaTexture(GLuint src, uint32_t mask) {
  static const bool off = Env("NXGL_GAMMA_SHADER");  // A/B: gama no shader, como no GLES2
  if (off || !mask || !V.ready || !gamma::Init()) return 0;
  auto sit = g_texs.find(src); if (sit == g_texs.end()) return 0;
  GTex& s = sit->second;
  if (s.depth || !s.w) return 0;
  if (!s.img) Realize(s);
  if (!s.img) return 0;
  auto& d = gamma::g_cache[{src, mask}];
  if (!d.id) { d.id = g_nextName++; g_texs[d.id]; }
  GTex& dt = g_texs[d.id];
  if (d.srcVersion != s.version || !dt.img) {
    if (!gamma::Build(src, g_texs[src], d.id, dt, mask)) return 0;
    d.srcVersion = g_texs[src].version;
  }
  dt.minF = s.minF; dt.magF = s.magF; dt.wrapS = s.wrapS; dt.wrapT = s.wrapT;
  return d.id;
}
bool PresentDirect(GLuint texture) {
  static const bool off = Env("NXGL_PRESENT_PASS");  // A/B: volta ao passe de apresentação do renderer
  if (off || !nxgl::display::Active() || !texture || g_texs.find(texture) == g_texs.end()) return false;
  g_directPresent = texture;
  return true;
}
void PresentSize(int& w, int& h) { InitDevice(); w = int(g_presentW); h = int(g_presentH); }
void ReadPixelsAsync(int x, int y, int w, int h, std::function<void(const uint8_t*)> done) {
  if (w <= 0 || h <= 0) return;
  GFbo* f = nullptr; if (S.fbo) { auto it = g_fbos.find(S.fbo); if (it != g_fbos.end()) f = &it->second; }
  auto sit = g_texs.find(ColorOf(f)); if (sit == g_texs.end()) return;
  GTex& src = sit->second;
  if (BytesPerTexel(src.fmt) != 4) return;
  FlushPass();
  BeginRecording();
  Realize(src);
  EnsureTransfer(sit->first, src);
  if (!src.img) return;
  VkCommandBuffer cb = Cur().main;
  Barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  auto st = AllocFrom(Cur().stream, size_t(w) * h * 4, 16, kStreamUsage);
  if (st.buf != Cur().stream.buf) return;  // só no anel (o buffer extra morre antes da entrega)
  VkBufferImageCopy r{};
  r.bufferOffset = st.off; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, f ? uint32_t(f->colorLevel) : 0, 0, 1};
  r.imageOffset = {x, y, 0}; r.imageExtent = {uint32_t(w), uint32_t(h), 1};
  vkCmdCopyImageToBuffer(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, st.buf, 1, &r);
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  src.useBatch = g_batch;
  Cur().readbacks.push_back({st.ptr, std::move(done)});
}
Stats TakeStats() { Stats s = g_stats; g_stats = Stats{}; return s; }
const char* DeviceName() { return V.name.c_str(); }
}  // namespace nxgl

// ================================================================================================ GL
extern "C" {

void nxglActiveTexture(GLenum texture) { S.unit = int(texture - GL_TEXTURE0) & 31; }
void nxglAttachShader(GLuint program, GLuint shader) {
  auto& p = g_progs[program]; auto& s = g_shaders[shader];
  if (s.type == GL_VERTEX_SHADER) p.vs = shader; else p.fs = shader;
}
void nxglBindAttribLocation(GLuint program, GLuint index, const GLchar* name) { g_progs[program].bindAttr[name] = index; }
void nxglBindBuffer(GLenum target, GLuint buffer) { if (target == GL_ARRAY_BUFFER) S.arrayBuffer = buffer; else S.elementBuffer = buffer; }
void nxglBindFramebuffer(GLenum, GLuint framebuffer) { S.fbo = framebuffer; }
void nxglBindRenderbuffer(GLenum, GLuint renderbuffer) { S.renderbuffer = renderbuffer; }
void nxglBindTexture(GLenum, GLuint texture) { S.tex[S.unit] = texture; if (texture) g_texs[texture]; }
void nxglBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha) { S.eqRGB = modeRGB; S.eqA = modeAlpha; }
void nxglBlendFuncSeparate(GLenum a, GLenum b, GLenum c, GLenum d) { S.srcRGB = a; S.dstRGB = b; S.srcA = c; S.dstA = d; }

void nxglBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
  GLuint id = target == GL_ARRAY_BUFFER ? S.arrayBuffer : S.elementBuffer;
  if (!id) return;
  GBuf& b = g_bufs[id];
  if (!V.ready) InitDevice();
  size_t n = size_t(std::max<GLsizeiptr>(size, 4));
  bool stream = usage == GL_STREAM_DRAW || usage == GL_DYNAMIC_DRAW;
  if (b.own) {
    // reaproveita o buffer próprio se ninguém em voo o lê e cabe; senão órfão
    if (!stream && b.size >= n && b.useBatch < g_batch && !g_slots[(g_cur + 1) % kSlots].pending) {
      if (data) std::memcpy(b.ptr, data, size_t(size));
      b.size = n;
      return;
    }
    VkBuffer vb = b.vk; VmaAllocation a = b.own;
    Cur().deletions.push_back([vb, a] { vmaDestroyBuffer(V.vma, vb, a); });
    b.own = VK_NULL_HANDLE; b.vk = VK_NULL_HANDLE;
  }
  if (stream) {
    auto r = StreamAlloc(n);
    b.vk = r.buf; b.off = r.off; b.ptr = r.ptr; b.size = n; b.ringBatchFrame = g_frameSerial;
  } else {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = n; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo inf{};
    VKCHECK(vmaCreateBuffer(V.vma, &bi, &ai, &b.vk, &b.own, &inf));
    b.off = 0; b.ptr = static_cast<uint8_t*>(inf.pMappedData); b.size = n;
  }
  if (data) std::memcpy(b.ptr, data, size_t(size));
  b.useBatch = 0;
}
void nxglBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
  GLuint id = target == GL_ARRAY_BUFFER ? S.arrayBuffer : S.elementBuffer;
  auto it = g_bufs.find(id); if (it == g_bufs.end() || !it->second.vk) return;
  GBuf& b = it->second;
  if (b.useBatch >= g_batch - 1 || (!b.own && b.ringBatchFrame != g_frameSerial)) {
    // em uso pela GPU (ou de outro quadro): cópia nova no anel com o conteúdo antigo + a parte nova
    auto r = StreamAlloc(b.size); std::memcpy(r.ptr, b.ptr, b.size);
    if (b.own) { VkBuffer vb = b.vk; VmaAllocation a = b.own; Cur().deletions.push_back([vb, a] { vmaDestroyBuffer(V.vma, vb, a); }); b.own = VK_NULL_HANDLE; }
    b.vk = r.buf; b.off = r.off; b.ptr = r.ptr; b.ringBatchFrame = g_frameSerial; b.useBatch = 0;
  }
  if (size_t(offset + size) <= b.size) std::memcpy(b.ptr + offset, data, size_t(size));
}
GLenum nxglCheckFramebufferStatus(GLenum) { return GL_FRAMEBUFFER_COMPLETE; }

void nxglClear(GLbitfield mask) {
  EnsurePass();
  bool c = (mask & GL_COLOR_BUFFER_BIT) && P.colorTex && S.colorMask;
  bool d = (mask & GL_DEPTH_BUFFER_BIT) && P.depthTex && S.depthMask;
  if (!c && !d) return;
  VkRect2D r = FullOrScissor();
  bool full = r.offset.x == 0 && r.offset.y == 0 && r.extent.width == P.w && r.extent.height == P.h;
  if (P.ops.empty() && full) {
    // começo do passe: vira loadOp CLEAR (no tiler a limpeza é de graça)
    if (c && S.colorMask == 0xF) { P.colorLoad = VK_ATTACHMENT_LOAD_OP_CLEAR; P.cc.color = {{S.clearColor[0], S.clearColor[1], S.clearColor[2], S.clearColor[3]}}; c = false; }
    if (d) { P.depthLoad = VK_ATTACHMENT_LOAD_OP_CLEAR; P.dc.depthStencil = {S.clearDepth, 0}; d = false; }
    if (!c && !d) return;
  }
  if (!r.extent.width || !r.extent.height) return;
  if (c && S.colorMask != 0xF) { static int w = 0; if (w++ < 4) std::fprintf(stderr, "[nxgl] limpeza com máscara de cor parcial %x: limpando tudo\n", S.colorMask); }
  Op op{}; op.draw = false;
  uint32_t n = 0;
  if (c) { op.c.att[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; op.c.att[n].colorAttachment = 0; op.c.att[n].clearValue.color = {{S.clearColor[0], S.clearColor[1], S.clearColor[2], S.clearColor[3]}}; ++n; }
  if (d) { op.c.att[n].aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; op.c.att[n].clearValue.depthStencil = {S.clearDepth, 0}; ++n; }
  op.c.n = n; op.c.rect = {r, 0, 1};
  P.ops.push_back(op);
}
void nxglClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { S.clearColor[0] = r; S.clearColor[1] = g; S.clearColor[2] = b; S.clearColor[3] = a; }
void nxglClearDepthf(GLfloat d) { S.clearDepth = d; }
void nxglColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { S.colorMask = uint8_t((r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0)); }
void nxglCompileShader(GLuint shader) {
  auto& s = g_shaders[shader];
  // O mesmo VS/PS aparece em vários pares: a conversão (4 ms no A35) fica guardada pela fonte.
  static std::unordered_map<std::string, std::shared_future<nier::render::vk::Converted>> memo;
  static size_t memoBytes = 0;
  const bool vertex = s.type == GL_VERTEX_SHADER;
  std::string key = (vertex ? "v" : "f") + s.src;
  auto found = memo.find(key);
  if (found == memo.end()) {
    if (memoBytes > (12u << 20)) { memo.clear(); memoBytes = 0; }
    memoBytes += 2 * key.size();
    auto convert = [source = s.src, vertex] {
      using namespace nier::render::vk;
      return ConvertEssl(source, vertex ? Stage::Vertex : Stage::Fragment);
    };
    found = memo.emplace(std::move(key), ShaderJobs().Post(std::move(convert)).share()).first;
  }
  s.prepared = found->second;
}

void nxglCopyTexSubImage2D(GLenum, GLint level, GLint xoff, GLint yoff, GLint x, GLint y, GLsizei w, GLsizei h) {
  GTex* dst = BoundTex(); if (!dst || w <= 0 || h <= 0) return;
  GFbo* f = nullptr; if (S.fbo) { auto it = g_fbos.find(S.fbo); if (it != g_fbos.end()) f = &it->second; }
  GLuint srcId = ColorOf(f); auto sit = g_texs.find(srcId); if (sit == g_texs.end()) return;
  GTex& src = sit->second;
  FlushPass();
  BeginRecording();
  Realize(src); Realize(*dst);
  EnsureTransfer(srcId, src); EnsureTransfer(S.tex[S.unit], *dst);
  if (!src.img || !dst->img) return;
  VkCommandBuffer cb = Cur().main;
  Barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  Barrier(cb, *dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  if (src.fmt == dst->fmt) {
    VkImageCopy c{};
    c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, f ? uint32_t(f->colorLevel) : 0, 0, 1}; c.srcOffset = {x, y, 0};
    c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(level), 0, 1}; c.dstOffset = {xoff, yoff, 0};
    c.extent = {uint32_t(w), uint32_t(h), 1};
    vkCmdCopyImage(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
  } else {
    VkImageBlit b{};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.srcOffsets[0] = {x, y, 0}; b.srcOffsets[1] = {x + w, y + h, 1};
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(level), 0, 1}; b.dstOffsets[0] = {xoff, yoff, 0}; b.dstOffsets[1] = {xoff + w, yoff + h, 1};
    vkCmdBlitImage(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
  }
  dst->hasContent = true; dst->useBatch = src.useBatch = g_batch; ++dst->version;
}
GLuint nxglCreateProgram(void) { GLuint id = g_nextName++; g_progs[id].id = id; return id; }
GLuint nxglCreateShader(GLenum type) { GLuint id = g_nextName++; g_shaders[id].type = type; return id; }
void nxglCullFace(GLenum mode) { S.cullFace = mode; }
void nxglDeleteBuffers(GLsizei n, const GLuint* ids) {
  for (GLsizei i = 0; i < n; ++i) {
    auto it = g_bufs.find(ids[i]); if (it == g_bufs.end()) continue;
    if (it->second.own) { VkBuffer vb = it->second.vk; VmaAllocation a = it->second.own; Cur().deletions.push_back([vb, a] { vmaDestroyBuffer(V.vma, vb, a); }); }
    g_bufs.erase(it);
  }
}
void nxglDeleteFramebuffers(GLsizei n, const GLuint* ids) { for (GLsizei i = 0; i < n; ++i) g_fbos.erase(ids[i]); }
void nxglDeleteProgram(GLuint program) {
  auto it = g_progs.find(program); if (it == g_progs.end()) return;
  // módulos/layout continuam (pipelines em cache os referenciam); o volume é pequeno
  g_progs.erase(it);
}
void nxglDeleteRenderbuffers(GLsizei n, const GLuint* ids) { nxglDeleteTextures(n, ids); }
void nxglDeleteShader(GLuint) {}
void nxglDeleteTextures(GLsizei n, const GLuint* ids) {
  auto release = [](GLuint id) {
    auto it = g_texs.find(id);
    if (it == g_texs.end() || id == g_whiteTex) return;
    if (TexInOpenPass(id)) FlushPass();
    for (auto& bound : S.tex) if (bound == id) bound = 0;
    DestroyTexImage(it->second);
    g_texs.erase(it);
  };
  for (GLsizei i = 0; i < n; ++i) {
    const GLuint id = ids[i];
    auto it = gamma::g_cache.lower_bound({id, 0});
    while (it != gamma::g_cache.end() && it->first.first == id) {
      release(it->second.id);
      it = gamma::g_cache.erase(it);
    }
    release(id);
  }
}
void nxglDepthFunc(GLenum func) { S.depthFunc = func; }
void nxglDepthMask(GLboolean flag) { S.depthMask = flag; }
void nxglDepthRangef(GLfloat n, GLfloat f) { S.depthN = n; S.depthF = f; }
void nxglDisable(GLenum cap) {
  switch (cap) { case GL_BLEND: S.blend = false; break; case GL_DEPTH_TEST: S.depthTest = false; break; case GL_CULL_FACE: S.cull = false; break; case GL_SCISSOR_TEST: S.scissorTest = false; break; }
}
void nxglDisableVertexAttribArray(GLuint index) { if (index < 16) S.attribs[index].enabled = false; }
void nxglDiscardFramebufferEXT(GLenum, GLsizei num, const GLenum* att) {
  bool depth = false;
  bool colorAtt = false;
  for (GLsizei i = 0; i < num; ++i) if (att[i] == GL_DEPTH_ATTACHMENT || att[i] == GL_STENCIL_ATTACHMENT) depth = true; else if (att[i] == GL_COLOR_ATTACHMENT0) colorAtt = true;
  GFbo* f = nullptr; if (S.fbo) { auto it = g_fbos.find(S.fbo); if (it != g_fbos.end()) f = &it->second; }
  if (colorAtt && f && f->color) {  // conteúdo de cor sem valor (o próximo passe regrava tudo): entra sem carregar da memória
    if (P.open && P.colorTex == f->color) FlushPass();
    auto it = g_texs.find(f->color); if (it != g_texs.end()) it->second.discarded = true;
  }
  if (!depth) return;
  if (!f || !f->depth) return;
  if (P.open && P.depthTex == f->depth) P.depthDiscard = true;
  else { auto it = g_texs.find(f->depth); if (it != g_texs.end()) it->second.discarded = true; }
}
void nxglDrawArrays(GLenum mode, GLint first, GLsizei count) { Draw(mode, uint32_t(count), false, 0, 0, uint32_t(first)); }
void nxglDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) { Draw(mode, uint32_t(count), true, type, reinterpret_cast<uintptr_t>(indices), 0); }
void nxglEnable(GLenum cap) {
  switch (cap) { case GL_BLEND: S.blend = true; break; case GL_DEPTH_TEST: S.depthTest = true; break; case GL_CULL_FACE: S.cull = true; break; case GL_SCISSOR_TEST: S.scissorTest = true; break; }
}
void nxglEnableVertexAttribArray(GLuint index) { if (index < 16) S.attribs[index].enabled = true; }
void nxglFinish(void) { Submit(true); BeginRecording(); }
void nxglFramebufferRenderbuffer(GLenum, GLenum attachment, GLenum, GLuint rb) {
  auto& f = g_fbos[S.fbo];
  if (attachment == GL_DEPTH_ATTACHMENT) { f.depth = rb; f.depthRb = true; }
  else if (attachment == GL_COLOR_ATTACHMENT0) f.color = rb;
}
void nxglFramebufferTexture2D(GLenum, GLenum attachment, GLenum, GLuint texture, GLint level) {
  auto& f = g_fbos[S.fbo];
  if (attachment == GL_DEPTH_ATTACHMENT) { f.depth = texture; f.depthRb = false; }
  else if (attachment == GL_COLOR_ATTACHMENT0) { f.color = texture; f.colorLevel = level; }
}
void nxglFrontFace(GLenum mode) { S.frontFace = mode; }
void nxglGenBuffers(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; ++i) { ids[i] = g_nextName++; g_bufs[ids[i]]; } }
void nxglGenerateMipmap(GLenum) {
  GTex* t = BoundTex(); if (!t) return;
  if (!t->img) { t->wantMips = true; return; }
  // imagem já existe: recria com cadeia completa a partir do nível 0 (caso raro; o renderer gera no 1º envio)
  static int w = 0; if (w++ < 3) std::fprintf(stderr, "[nxgl] glGenerateMipmap depois do 1º uso: ignorado\n");
}
void nxglGenFramebuffers(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; ++i) { ids[i] = g_nextName++; g_fbos[ids[i]]; } }
void nxglGenRenderbuffers(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; ++i) { ids[i] = g_nextName++; g_texs[ids[i]].renderbuffer = true; } }
void nxglGenTextures(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; ++i) { ids[i] = g_nextName++; g_texs[ids[i]]; } }
void nxglGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei* length, GLint* size, GLenum* type, GLchar* name) {
  auto& p = g_progs[program];
  if (index >= p.locs.size()) { if (length) *length = 0; return; }
  const auto& e = p.locs[index];
  std::string n = e.arraySize > 1 ? e.name + "[0]" : e.name;
  if (name && bufSize > 0) { std::snprintf(name, size_t(bufSize), "%s", n.c_str()); }
  if (length) *length = GLsizei(n.size());
  if (size) *size = GLint(e.arraySize);
  if (type) *type = e.type;
}
GLenum nxglGetError(void) { return GL_NO_ERROR; }
void nxglGetIntegerv(GLenum pname, GLint* data) {
  switch (pname) {
    case GL_MAX_VERTEX_UNIFORM_VECTORS: case GL_MAX_FRAGMENT_UNIFORM_VECTORS: *data = 1024; break;
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: *data = 8; break;
    case GL_MAX_TEXTURE_SIZE: *data = int(V.props.limits.maxImageDimension2D); break;
    default: *data = 0;
  }
}
void nxglGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei* length, GLchar* log) {
  auto& p = g_progs[program]; if (bufSize > 0) std::snprintf(log, size_t(bufSize), "%s", p.log.c_str()); if (length) *length = GLsizei(p.log.size());
}
void nxglGetProgramiv(GLuint program, GLenum pname, GLint* params) {
  auto& p = g_progs[program];
  if (pname == GL_LINK_STATUS) *params = p.linked;
  else if (pname == GL_ACTIVE_UNIFORMS) *params = GLint(p.locs.size());
  else *params = 0;
}
void nxglGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* log) {
  const auto& s = g_shaders[shader];
  const std::string_view error = s.prepared.valid() ? s.prepared.get().error : std::string_view{};
  if (bufSize > 0) std::snprintf(log, size_t(bufSize), "%.*s", int(error.size()), error.empty() ? "" : error.data());
  if (length) *length = GLsizei(error.size());
}
void nxglGetShaderiv(GLuint shader, GLenum pname, GLint* params) {
  const auto& s = g_shaders[shader];
  *params = pname == GL_COMPILE_STATUS && s.prepared.valid() && s.prepared.get().ok;
}
const GLubyte* nxglGetString(GLenum name) {
  if (!V.ready) InitDevice();
  const std::string& s = name == GL_RENDERER ? g_strRenderer : name == GL_EXTENSIONS ? g_strExtensions : name == GL_VERSION ? g_strVersion : g_strVersion;
  return reinterpret_cast<const GLubyte*>(s.c_str());
}
GLint nxglGetUniformLocation(GLuint program, const GLchar* name) {
  auto& p = g_progs[program];
  std::string n = name; uint32_t elem = 0;
  size_t br = n.find('[');
  if (br != std::string::npos) { elem = uint32_t(std::strtoul(n.c_str() + br + 1, nullptr, 10)); n = n.substr(0, br); }
  for (size_t i = 0; i < p.locs.size(); ++i)
    if (p.locs[i].name == n) { if (elem >= p.locs[i].arraySize) return -1; return GLint((i << 12) | elem); }
  return -1;
}

void nxglLinkProgram(GLuint program) {
  if (!V.ready) InitDevice();
  auto& p = g_progs[program];
  p.linked = false; p.log.clear(); p.locs.clear(); p.samplers.clear();
  auto vsIt = g_shaders.find(p.vs), fsIt = g_shaders.find(p.fs);
  if (vsIt == g_shaders.end() || fsIt == g_shaders.end()) { p.log = "sem VS/PS"; return; }
  using nier::render::vk::ConvertEssl; using nier::render::vk::Stage;
  auto prepared = [](const GShader& shader, Stage stage) {
    // Attribute locations can differ between programs, so each link gets its own copy.
    if (shader.prepared.valid()) return shader.prepared.get();
    return ShaderJobs().Post([&] { return ConvertEssl(shader.src, stage); }).get();
  };
  auto cv = prepared(vsIt->second, Stage::Vertex), cf = prepared(fsIt->second, Stage::Fragment);
  if (!cv.ok || !cf.ok) { p.log = cv.error + cf.error; return; }
  // atributos com nome livre (blit "p"): posição pelo glBindAttribLocation
  for (auto& [name, loc] : p.bindAttr) {
    if (name.size() > 1 && name[0] == 'a' && std::isdigit(uint8_t(name[1]))) continue;
    std::string from = ") in vec2 " + name + ";", from4 = ") in vec4 " + name + ";";
    for (const std::string& f : {from, from4}) {
      size_t at = cv.source.find(f);
      if (at == std::string::npos) continue;
      size_t lp = cv.source.rfind("layout(location = ", at);
      if (lp != std::string::npos) { cv.source.replace(lp, at - lp, "layout(location = " + std::to_string(loc)); cv.inputMask |= 1u << loc; }
    }
  }
  // NXGL_SHADER_OVERRIDE=<dir>: <hash da fonte ORIGINAL do tradutor>.main.frag/.vert trazem só o main() reescrito à mão
  // (mesma saída); o cabeçalho (bloco de uniformes, amostradores, entradas) vem da conversão atual.
  if (const char* od = std::getenv("NXGL_SHADER_OVERRIDE")) {
    for (int st = 0; st < 2; ++st) {
      auto& c = st ? cf : cv;
      const std::string& raw = st ? fsIt->second.src : vsIt->second.src;
      char name[32]; std::snprintf(name, sizeof name, "%016llx.main.%s", (unsigned long long)Fnv(raw.data(), raw.size()), st ? "frag" : "vert");
      std::optional<std::string> direct;
      const std::string* replacement = nullptr;
      if (g_shaderOverridesLoaded) {
        if (auto found = g_shaderOverrides.find(name); found != g_shaderOverrides.end()) replacement = &found->second;
      } else {
        direct = ReadShaderOverride(std::string(od) + "/" + name);
        if (direct) replacement = &*direct;
      }
      if (replacement) {
        size_t m = c.source.find("void main()");
        if (m != std::string::npos) {
          c.source.replace(m, std::string::npos, *replacement);
          std::fprintf(stderr, "[nxgl] shader substituído: %s/%s\n", od, name);
        }
      }
    }
  }
  auto vertexSpirv = PrepareSpirv(cv.source, false);
  auto fragmentSpirv = PrepareSpirv(cf.source, true);
  if (const char* dd = std::getenv("NXGL_DUMP_DIR")) {  // fontes convertidas, por programa (diagnóstico)
    char n[96];
    std::snprintf(n, sizeof n, "%s/p%u_%016llx.vert", dd, program, (unsigned long long)Fnv(cv.source.data(), cv.source.size())); if (FILE* f = std::fopen(n, "w")) { std::fputs(cv.source.c_str(), f); std::fclose(f); }
    std::snprintf(n, sizeof n, "%s/p%u_%016llx.frag", dd, program, (unsigned long long)Fnv(cf.source.data(), cf.source.size())); if (FILE* f = std::fopen(n, "w")) { std::fputs(cf.source.c_str(), f); std::fclose(f); }
    std::snprintf(n, sizeof n, "%s/p%u_%016llx.raw.frag", dd, program, (unsigned long long)Fnv(fsIt->second.src.data(), fsIt->second.src.size())); if (FILE* f = std::fopen(n, "w")) { std::fputs(fsIt->second.src.c_str(), f); std::fclose(f); }
  }
  // uniformes: VS (estágio 0) e PS (1); mesmo nome nos dois = uma posição, duas escritas
  p.ubo[0].assign(cv.uniformBytes, 0); p.ubo[1].assign(cf.uniformBytes, 0);
  auto addUniforms = [&](const nier::render::vk::Converted& c, uint8_t stage) {
    for (const auto& u : c.uniforms) {
      size_t i = 0; for (; i < p.locs.size(); ++i) if (p.locs[i].name == u.name) break;
      if (i == p.locs.size()) { p.locs.push_back({}); p.locs.back().name = u.name; }
      auto& e = p.locs[i];
      e.arraySize = std::max(e.arraySize, u.count);
      e.type = u.isInt ? GL_INT : u.components == 4 ? GL_FLOAT_VEC4 : u.components == 2 ? GL_FLOAT_VEC2 : GL_FLOAT;
      e.refs.push_back({stage, u.offset, u.count, u.components, u.isInt});
    }
  };
  addUniforms(cv, 0); addUniforms(cf, 1);
  // amostradores: binding = slot (PS) ou 32 + slot (VS); nome T<n>/t/VT<n>
  uint64_t mask = 0;
  auto addSamplers = [&](const nier::render::vk::Converted& c, bool vs) {
    const std::string& src = c.source;
    for (size_t at = 0; (at = src.find("layout(set = 1, binding = ", at)) != std::string::npos; ++at) {
      uint32_t binding = uint32_t(std::strtoul(src.c_str() + at + 26, nullptr, 10));
      size_t nameEnd = src.find(';', at), nameStart = src.rfind(' ', nameEnd);
      std::string name = src.substr(nameStart + 1, nameEnd - nameStart - 1);
      mask |= 1ull << binding;
      LocEntry e; e.name = name; e.samplerIdx = int(p.samplers.size()); e.type = GL_SAMPLER_2D;
      p.samplers.push_back({binding, 0});
      p.locs.push_back(e);
      (void)vs;
    }
  };
  addSamplers(cv, true); addSamplers(cf, false);
  std::vector<uint32_t> sv, sf; std::string log;
  if (!vertexSpirv.Finish(sv, log, &p.code[0])) { p.log = "VS: " + log; std::fprintf(stderr, "[nxgl] VS não compilou: %s\n%s\n", log.c_str(), cv.source.c_str()); return; }
  if (!fragmentSpirv.Finish(sf, log, &p.code[1])) { p.log = "PS: " + log; std::fprintf(stderr, "[nxgl] PS não compilou: %s\n%s\n", log.c_str(), cf.source.c_str()); return; }
  for (int s = 0; s < 2; ++s) {
    auto& code = s ? sf : sv;
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = code.size() * 4; ci.pCode = code.data();
    VKCHECK(vkCreateShaderModule(V.dev, &ci, nullptr, &p.mods[s]));
  }
  // variantes do pré-passe por desenho (ver Draw): só PS grande com discard no corpo. NXGL_PREPASS_MIN=<linhas>
  // (padrão 300; 0 desliga).
  p.modPre = p.modNoKill = VK_NULL_HANDLE; p.alphaBlock = false;
  {
    static const int preMin = std::getenv("NXGL_PREPASS_MIN") ? std::atoi(std::getenv("NXGL_PREPASS_MIN")) : 300;
    const std::string& src = cf.source;
    const size_t m = src.find("void main()");
    size_t lim = src.find("if (!pass) discard;");
    p.alphaBlock = lim != std::string::npos;
    if (lim == std::string::npos) lim = src.size();
    const size_t last = lim ? src.rfind("discard;", lim - 1) : std::string::npos;
    if (preMin > 0 && m != std::string::npos && last != std::string::npos && last > m &&
        std::count(src.begin(), src.end(), '\n') >= preMin) {
      const size_t eol = src.find('\n', last);
      std::string pre = src.substr(0, eol + 1);
      { const double hdr = double(std::count(src.begin(), src.begin() + m, '\n')), full = double(std::count(src.begin(), src.end(), '\n')) - hdr, part = double(std::count(src.begin(), src.begin() + eol, '\n')) - hdr;
        p.preRatio = float(std::clamp(part / std::max(full, 1.0), 0.02, 1.0)); }
      int depthBr = 0; for (size_t i = m; i < eol; ++i) depthBr += src[i] == '{' ? 1 : src[i] == '}' ? -1 : 0;
      for (int i = 0; i < depthBr; ++i) pre += "}\n";
      std::string nk = src;
      for (size_t at = m; (at = nk.find("discard;", at)) != std::string::npos && at < lim; ++at) nk.replace(at, 8, ";       ");
      std::vector<uint32_t> s1, s2; std::string l2;
      auto preSpirv = PrepareSpirv(pre, true);
      auto noKillSpirv = PrepareSpirv(nk, true);
      if (preSpirv.Finish(s1, l2, &p.code[2]) && noKillSpirv.Finish(s2, l2, &p.code[3])) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = s1.size() * 4; ci.pCode = s1.data(); VKCHECK(vkCreateShaderModule(V.dev, &ci, nullptr, &p.modPre));
        ci.codeSize = s2.size() * 4; ci.pCode = s2.data(); VKCHECK(vkCreateShaderModule(V.dev, &ci, nullptr, &p.modNoKill));
        if (const char* dd = std::getenv("NXGL_DUMP_DIR")) { char n[96]; std::snprintf(n, sizeof n, "%s/p%u_pre.txt", dd, program); if (FILE* f = std::fopen(n, "w")) { std::fputs(pre.c_str(), f); std::fclose(f); } }
      } else std::fprintf(stderr, "[nxgl] pré-passe: variante não compilou (programa %u): %s\n", program, l2.c_str());
    }
  }
  p.samplerMask = mask;
  p.texLayout = mask ? TexLayout(mask) : VK_NULL_HANDLE;
  VkDescriptorSetLayout sets[2] = {g_uboLayout, p.texLayout ? p.texLayout : TexLayout(0)};
  VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  li.setLayoutCount = 2; li.pSetLayouts = sets;
  VKCHECK(vkCreatePipelineLayout(V.dev, &li, nullptr, &p.layout));
  p.inputMask = cv.inputMask;
  p.dirty[0] = p.dirty[1] = true; p.lastOff[0] = p.lastOff[1] = ~VkDeviceSize(0);
  p.linked = true;
}
void nxglPixelStorei(GLenum pname, GLint param) { if (pname == GL_UNPACK_ALIGNMENT) S.unpackAlign = std::max(1, param); else if (pname == GL_PACK_ALIGNMENT) S.packAlign = std::max(1, param); }

void nxglReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum, GLenum, void* pixels) {
  if (w <= 0 || h <= 0) return;
  GFbo* f = nullptr; if (S.fbo) { auto it = g_fbos.find(S.fbo); if (it != g_fbos.end()) f = &it->second; }
  auto sit = g_texs.find(ColorOf(f)); if (sit == g_texs.end()) return;
  GTex& src = sit->second;
  FlushPass();
  BeginRecording();
  Realize(src);
  EnsureTransfer(sit->first, src);
  if (!src.img) { std::memset(pixels, 0, size_t(w) * h * 4); return; }
  VkCommandBuffer cb = Cur().main;
  Barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  uint32_t bpp = BytesPerTexel(src.fmt);
  auto st = StreamAlloc(size_t(w) * h * bpp, 16);
  VkBufferImageCopy r{};
  r.bufferOffset = st.off; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, f ? uint32_t(f->colorLevel) : 0, 0, 1};
  r.imageOffset = {x, y, 0}; r.imageExtent = {uint32_t(w), uint32_t(h), 1};
  vkCmdCopyImageToBuffer(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, st.buf, 1, &r);
  VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
  src.useBatch = g_batch;
  ++g_stats.readbacks;
  Submit(true);
  BeginRecording();
  vmaInvalidateAllocation(V.vma, Cur().stream.alloc, 0, VK_WHOLE_SIZE);
  uint8_t* out = static_cast<uint8_t*>(pixels);
  if (bpp == 4) std::memcpy(out, st.ptr, size_t(w) * h * 4);
  else for (size_t i = 0; i < size_t(w) * h; ++i) { out[i * 4] = out[i * 4 + 1] = out[i * 4 + 2] = st.ptr[i * bpp]; out[i * 4 + 3] = 255; }
}
void nxglRenderbufferStorage(GLenum, GLenum, GLsizei w, GLsizei h) {
  auto& t = g_texs[S.renderbuffer];
  if (t.img && (t.w != uint32_t(w) || t.h != uint32_t(h))) DestroyTexImage(t);
  t.w = uint32_t(w); t.h = uint32_t(h); t.depth = true; t.renderbuffer = true; t.fmt = V.depthFormat; t.hasContent = false;
}
void nxglScissor(GLint x, GLint y, GLsizei w, GLsizei h) { S.sc[0] = x; S.sc[1] = y; S.sc[2] = w; S.sc[3] = h; }
void nxglShaderSource(GLuint shader, GLsizei count, const GLchar* const* str, const GLint* len) {
  g_shaders[shader].prepared = {};
  auto& s = g_shaders[shader]; s.src.clear();
  for (GLsizei i = 0; i < count; ++i) s.src += len && len[i] >= 0 ? std::string(str[i], size_t(len[i])) : std::string(str[i]);
}
void nxglTexImage2D(GLenum, GLint level, GLint, GLsizei w, GLsizei h, GLint, GLenum format, GLenum type, const void* pixels) {
  GTex* t = BoundTex(); if (!t || w <= 0 || h <= 0) return;
  if (!V.ready) InitDevice();
  GLuint id = S.tex[S.unit];
  bool depth = format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL_OES;
  VkFormat vf = V.depthFormat; VkComponentMapping swz{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
  std::vector<uint8_t> data;
  if (depth) swz = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ONE};
  else if (!ConvertUpload(format, type, uint32_t(w), uint32_t(h), pixels, vf, swz, data)) return;
  if (level == 0) {
    bool same = t->img && t->w == uint32_t(w) && t->h == uint32_t(h) && t->fmt == vf;
    if (!same) {
      if (t->img) { if (TexInOpenPass(id)) FlushPass(); DestroyTexImage(*t); }
      t->w = uint32_t(w); t->h = uint32_t(h); t->fmt = vf; t->swz = swz; t->depth = depth; t->glFormat = format;
      t->hasContent = false; t->discarded = false; t->wantMips = false;
      t->pending.clear(); t->pendingDims.clear();
    }
  }
  if (!pixels || depth) return;
  if (!t->img) {
    if (t->pending.size() <= size_t(level)) { t->pending.resize(size_t(level) + 1); t->pendingDims.resize(size_t(level) + 1); }
    t->pending[size_t(level)] = std::move(data); t->pendingDims[size_t(level)] = {uint32_t(w), uint32_t(h)};
    return;
  }
  if (uint32_t(level) >= t->levels) return;
  UploadLevel(*t, id, uint32_t(level), 0, 0, uint32_t(w), uint32_t(h), data);
}
void nxglTexParameteri(GLenum, GLenum pname, GLint param) {
  GTex* t = BoundTex(); if (!t) return;
  switch (pname) { case GL_TEXTURE_MIN_FILTER: t->minF = param; break; case GL_TEXTURE_MAG_FILTER: t->magF = param; break;
                   case GL_TEXTURE_WRAP_S: t->wrapS = param; break; case GL_TEXTURE_WRAP_T: t->wrapT = param; break; }
}
void nxglTexSubImage2D(GLenum, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void* pixels) {
  GTex* t = BoundTex(); if (!t || !pixels || w <= 0 || h <= 0) return;
  VkFormat vf; VkComponentMapping swz; std::vector<uint8_t> data;
  if (!ConvertUpload(format, type, uint32_t(w), uint32_t(h), pixels, vf, swz, data)) return;
  if (!t->img) {
    if (level == 0 && x == 0 && y == 0 && uint32_t(w) == t->w && uint32_t(h) == t->h) { t->pending.resize(1); t->pendingDims.resize(1); t->pending[0] = std::move(data); t->pendingDims[0] = {t->w, t->h}; return; }
    Realize(*t);
    if (!t->img) return;
  }
  if (uint32_t(level) >= t->levels) return;
  UploadLevel(*t, S.tex[S.unit], uint32_t(level), x, y, uint32_t(w), uint32_t(h), data);
}
void nxglUniform1f(GLint loc, GLfloat v0) { WriteUniform(loc, &v0, nullptr, 1, 1); }
void nxglUniform1i(GLint loc, GLint v0) { WriteUniform(loc, nullptr, &v0, 1, 1); }
void nxglUniform2f(GLint loc, GLfloat v0, GLfloat v1) { float v[2] = {v0, v1}; WriteUniform(loc, v, nullptr, 2, 1); }
void nxglUniform4f(GLint loc, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { float v[4] = {a, b, c, d}; WriteUniform(loc, v, nullptr, 4, 1); }
void nxglUniform4fv(GLint loc, GLsizei count, const GLfloat* v) { WriteUniform(loc, v, nullptr, 4, uint32_t(count)); }
void nxglUseProgram(GLuint program) { S.program = program; }
void nxglVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer) {
  if (index >= 16) return;
  auto& a = S.attribs[index];
  a.size = size; a.type = type; a.norm = normalized; a.stride = stride; a.buffer = S.arrayBuffer; a.offset = reinterpret_cast<uintptr_t>(pointer);
}
void nxglViewport(GLint x, GLint y, GLsizei w, GLsizei h) { S.vp[0] = x; S.vp[1] = y; S.vp[2] = w; S.vp[3] = h; }

// ---------------------------------------------------------------------------------------------- EGL
static uint32_t g_pbW = 1280, g_pbH = 720;
EGLDisplay nxeglGetDisplay(EGLNativeDisplayType) { return reinterpret_cast<EGLDisplay>(1); }
EGLBoolean nxeglInitialize(EGLDisplay, EGLint* major, EGLint* minor) { InitDevice(); if (major) *major = 1; if (minor) *minor = 4; return EGL_TRUE; }
EGLBoolean nxeglBindAPI(EGLenum) { return EGL_TRUE; }
EGLBoolean nxeglChooseConfig(EGLDisplay, const EGLint*, EGLConfig* configs, EGLint, EGLint* num) { if (configs) *configs = reinterpret_cast<EGLConfig>(1); if (num) *num = 1; return EGL_TRUE; }
EGLSurface nxeglCreatePbufferSurface(EGLDisplay, EGLConfig, const EGLint* attrs) {
  (void)attrs;  // o tamanho é o do quadro apresentado (nxgl::PresentSize), não o pedido pelo renderer
  InitDevice();
  g_pbW = g_presentW; g_pbH = g_presentH;
  GTex& bb = g_texs[kBackbuffer];
  bb.w = g_pbW; bb.h = g_pbH; bb.fmt = VK_FORMAT_R8G8B8A8_UNORM;
  bb.needTransfer = true;  // sempre copiado (tela/captura)
  return reinterpret_cast<EGLSurface>(2);
}
EGLContext nxeglCreateContext(EGLDisplay, EGLConfig, EGLContext, const EGLint*) { return reinterpret_cast<EGLContext>(3); }
EGLBoolean nxeglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext) { return EGL_TRUE; }
EGLBoolean nxeglSwapBuffers(EGLDisplay, EGLSurface) { EndFrame(); return EGL_TRUE; }
EGLint nxeglGetError(void) { return EGL_SUCCESS; }
__eglMustCastToProperFunctionPointerType nxeglGetProcAddress(const char* name) {
  if (!std::strcmp(name, "glDiscardFramebufferEXT")) return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(&nxglDiscardFramebufferEXT);
  return nullptr;
}

}  // extern "C"

// SELECT+START (port/src/lifecycle.h): devolve a tela do menu antes da saída imediata.
extern "C" __attribute__((visibility("default"))) void nxgl_restore_display() { nxgl::display::Restore(); }
