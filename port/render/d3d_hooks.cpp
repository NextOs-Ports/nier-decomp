// Ganchos do Direct3D do NieR (endereços em nier_d3d.h / docs/D3D_MAP.md) sobre o código recompilado
// pelo ReXGlue. Cada gancho grava o comando para o renderizador GLES2 e, por padrão, ainda chama o D3D
// original (o rexgpu-null mantém fences/vblank). NIER_BYPASS_PM4=1 deixa de gerar PM4 nos desenhos
// (modelo DMC3), depois de provado que nada no jogo espera por eles.
//
// O renderizador liga sozinho no primeiro gancho quando NIER_NATIVE_RENDER está definido:
//   NIER_RENDER_WIDTH (>= 640, padrão 854), NIER_GLES2_SHADERS (dump ESSL privado), NIER_NO_CULL=1.
#include "nier_d3d.h"
#include "renderer.h"

#include <rex/hook.h>
#include <rex/ppc/func.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

REX_EXTERN(__imp__sub_82571508);  // DrawVertices
REX_EXTERN(__imp__sub_825718F8);  // DrawIndexedVertices
REX_EXTERN(__imp__sub_82571070);  // DrawVerticesUP
REX_EXTERN(__imp__sub_82585888);  // Resolve
REX_EXTERN(__imp__sub_8257AB38);  // Swap
REX_EXTERN(__imp__sub_8256BB90);  // SetRenderState(94) = intervalo de apresentação
REX_EXTERN(__imp__sub_8260C7D0);
REX_EXTERN(__imp__sub_825FA538);
REX_EXTERN(__imp__sub_82587940);  // ClearF(dev, flags, rect*, cor RGBA*, Z=f1, stencil)

// Backend nativo opcional: o hook mantém captura/estado; OFF usa a tradução.
extern "C" void nier_native_sub_82571508(PPCContext&, uint8_t*) __attribute__((weak));
extern "C" void nier_native_sub_825718F8(PPCContext&, uint8_t*) __attribute__((weak));
extern "C" void nier_native_sub_82571070(PPCContext&, uint8_t*) __attribute__((weak));
extern "C" void nier_native_sub_82585888(PPCContext&, uint8_t*) __attribute__((weak));
extern "C" void nier_native_sub_8257AB38(PPCContext&, uint8_t*) __attribute__((weak));
extern "C" void nier_native_sub_8256BB90(PPCContext&, uint8_t*) __attribute__((weak));
#define NIER_FORWARD_GUEST(name) do { \
  if (nier_native_##name) nier_native_##name(ctx, base); \
  else __imp__##name(ctx, base); \
} while (0)

namespace {
const uint8_t* ReadVirtual(uint32_t address, uint32_t size) {
  if (!address || uint64_t(address) + size > 0x100000000ull) return nullptr;
  return rex::system::kernel_memory()->TranslateVirtual<const uint8_t*>(address);
}

bool Ready() {
  static std::once_flag once;
  static bool on = false;
  std::call_once(once, [] {
    if (!std::getenv("NIER_NATIVE_RENDER")) return;
    nier::render::Config c;
    if (const char* w = std::getenv("NIER_RENDER_WIDTH")) { c.renderWidth = std::atoi(w); c.renderHeight = c.renderWidth * 9 / 16; }
    c.shaderDir = std::getenv("NIER_GLES2_SHADERS");
    c.bypassGuestPM4 = std::getenv("NIER_BYPASS_PM4") && std::atoi(std::getenv("NIER_BYPASS_PM4"));
    c.cull = !(std::getenv("NIER_NO_CULL") && std::atoi(std::getenv("NIER_NO_CULL")));
    nier::render::GuestMemory m{ReadVirtual, rex::system::kernel_memory()->physical_membase()};
    on = nier::render::Init(c, m);
  });
  return on;
}
bool Bypass() { return Ready() && nier::render::Settings().bypassGuestPM4; }
}  // namespace

REX_HOOK_RAW(sub_82571508) {
  if (Ready()) nier::render::RecordDraw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, 0, ctx.r6.u32, false);
  if (Bypass()) return;
  NIER_FORWARD_GUEST(sub_82571508);
}

REX_HOOK_RAW(sub_825718F8) {
  if (Ready()) nier::render::RecordDraw(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, true);
  if (Bypass()) return;
  NIER_FORWARD_GUEST(sub_825718F8);
}

// BeginVertices(dev, prim, vertexCount, stride): devolve em r3 o espaço onde o jogo escreve os vértices
// (o rastro de 07/11 mostrou r7 sem dados). Grava o desenho depois que o jogo preencher o bloco.
REX_HOOK_RAW(sub_82571070) {
  uint32_t device = ctx.r3.u32, prim = ctx.r4.u32, count = ctx.r5.u32, stride = ctx.r6.u32;
  NIER_FORWARD_GUEST(sub_82571070);
  if (Ready()) nier::render::RecordBeginVertices(device, prim, count, stride, ctx.r3.u32);
}

// Resolve(dev, flags, srcRect, destTex, destPoint, level, slice, clearColor*, clearZ=f1, …)
REX_HOOK_RAW(sub_82585888) {
  if (Ready()) {
    int32_t rect[4];
    const uint8_t* r = ctx.r5.u32 ? ReadVirtual(ctx.r5.u32, 16) : nullptr;
    if (r) for (int i = 0; i < 4; ++i) rect[i] = int32_t(nier::d3d::BE32(r + 4 * i));
    uint32_t argb = 0;
    if (const uint8_t* cc = ctx.r10.u32 ? ReadVirtual(ctx.r10.u32, 16) : nullptr) {  // D3DVECTOR4 RGBA
      auto c = [&](int i) { float v = nier::d3d::BEF(cc + 4 * i); return uint32_t(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + 0.5f); };
      argb = c(3) << 24 | c(0) << 16 | c(1) << 8 | c(2);
    }
    nier::render::RecordResolve(ctx.r3.u32, ctx.r4.u32, r ? rect : nullptr, ctx.r6.u32, argb, ctx.r8.u32, float(ctx.f1.f64));
  }
  NIER_FORWARD_GUEST(sub_82585888);
}

// ClearF público (docs/D3D_MAP.md: retângulo nulo = alvo inteiro; chama o interno 0x82587290). Sem ele a tela do
// guest começava preta todo quadro e as logos que esmaecem sobre fundo branco saíam escuras. NIER_NO_CLEARF=1 desliga.
REX_HOOK_RAW(sub_82587940) {
  static const bool off = std::getenv("NIER_NO_CLEARF") != nullptr;
  if (Ready() && !off) {
    int32_t rect[4];
    const uint8_t* r = ctx.r5.u32 ? ReadVirtual(ctx.r5.u32, 16) : nullptr;
    if (r) for (int i = 0; i < 4; ++i) rect[i] = int32_t(nier::d3d::BE32(r + 4 * i));
    uint32_t argb = 0;
    if (const uint8_t* cc = ctx.r6.u32 ? ReadVirtual(ctx.r6.u32, 16) : nullptr) {
      auto c = [&](int i) { float v = nier::d3d::BEF(cc + 4 * i); return uint32_t(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + 0.5f); };
      argb = c(3) << 24 | c(0) << 16 | c(1) << 8 | c(2);
    }
    nier::render::RecordClear(ctx.r3.u32, ctx.r4.u32, r ? rect : nullptr, argb, float(ctx.f1.f64));
  }
  __imp__sub_82587940(ctx, base);
}

REX_HOOK_RAW(sub_8257AB38) {
  NIER_FORWARD_GUEST(sub_8257AB38);
  if (Ready()) nier::render::Present();
}

REX_HOOK_RAW(sub_8256BB90) {
  // The guest's fallback state 4 schedules three vblanks. With a native
  // two-vblank ceiling, a frame that is ready earlier can use the next flip.
  static const bool two = [] {
    const char* v = std::getenv("NIER_PRESENT_MAX_VBLANKS");
    return std::getenv("NIER_NATIVE_RENDER") && v && std::strcmp(v,"2")==0;
  }();
  if (two && ctx.r4.u32 == 4) ctx.r4.u64 = 2;
  nier::render::RecordPresentInterval(ctx.r4.u32);
  NIER_FORWARD_GUEST(sub_8256BB90);
}


// The effect loader queues a LOAD_ALU_CONSTANT packet. The original still
// owns the command ring and resource fences. Mirror its inputs for native draws.
REX_HOOK_RAW(sub_8260C7D0) {
  if (Ready()) nier::render::LoadMaterialConstants(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                    ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
  __imp__sub_8260C7D0(ctx, base);
}
REX_HOOK_RAW(sub_825FA538) {
  if (Ready()) nier::render::EndMaterialPass(ctx.r4.u32);
  __imp__sub_825FA538(ctx, base);
}
