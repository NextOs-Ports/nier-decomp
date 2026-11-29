// Estado de amostrador, vértices e shaders aplicado a cada desenho. As folhas são inline: a
// tradução atravessa um alias fraco por ajuste e relê/regrava o mesmo registro big-endian a cada um.
#include <nier/decomp.h>
#include <cmath>
#include <initializer_list>
using namespace nier::guest;
DECLARE_REX_FUNC(sub_82574DB8); DECLARE_REX_FUNC(sub_8256F910); DECLARE_REX_FUNC(sub_8258B910);
DECLARE_REX_FUNC(sub_8260C7D0); DECLARE_REX_FUNC(sub_82571508); DECLARE_REX_FUNC(sub_825718F8);
DECLARE_REX_FUNC(sub_825D3010); DECLARE_REX_FUNC(sub_8256A030); DECLARE_REX_FUNC(sub_82570330);
DECLARE_REX_FUNC(sub_82570408);
namespace {
constexpr uint32_t kAniso = 0x82096B98u;   // fator por nível de anisotropia
uint64_t slot_bit(uint32_t slot) { return srd(1ull << 63, uint32_t(slot + 32)); }
uint64_t run_mask(uint32_t first, uint32_t count) {   // bits dos grupos de 4 registros [first, first+count)
  const uint32_t from = first >> 2, shift = (((first + count - 1) >> 2) - from) & 127;
  return srd(shift >= 64 ? ~0ull : uint64_t(int64_t(1ull << 63) >> shift), from);
}
// Registro de 24 bytes do amostrador: só as palavras 3 e 4 mudam nestes ajustes.
struct Sampler {
  uint8_t* base; uint32_t device, slot, at, w3, w4;
  Sampler(uint8_t* b, uint32_t d, uint32_t s) : base(b), device(d), slot(s), at((s + 48) * 24 + d), w3(ld32(b, at + 12)), w4(ld32(b, at + 16)) {}
  uint32_t mip(uint32_t mode) const {
    const uint32_t step = (mode >> 2) - 1, field = ((w3 >> 19) & 1) | (((w3 >> 21) & 0x7FF) << 1);
    return ((field & step) + (mode & ~step)) & 3;
  }
  void set_mip(uint32_t mode) { w4 = (w4 & ~3u) | mip(mode); }
  uint32_t aniso() const { return ld32(base, kAniso + ld8(base, device + slot + 12100) * 4u); }
  void filter_a(uint32_t v) {   // 8256BBC0
    const uint32_t hi = v >> 2, table = aniso(), other = ((w4 >> 10) & 1) | hi;
    w4 = (w4 & ~0x800u) | ((hi << 11) & 0x800u);
    const uint32_t x = ((table & ~(other - 1)) << 4) | hi | v, rot = (x << 21) | (x >> 11);
    w3 = (w3 & ~0x0E600000u) | (rot & 0x0E600000u);
    set_mip(ld8(base, device + slot + 12178));
  }
  void filter_b(uint32_t v) {   // 8256BD68
    const uint32_t hi = v >> 2, table = aniso(), other = ((w4 >> 11) & 1) | hi;
    w4 = (w4 & ~0x400u) | ((hi << 10) & 0x400u);
    const uint32_t x = ((table & ~(other - 1)) << 6) | hi | v, rot = (x << 19) | (x >> 13);
    w3 = (w3 & ~0x0E180000u) | (rot & 0x0E180000u);
    set_mip(ld8(base, device + slot + 12178));
  }
  void mip_mode(uint32_t keep, uint32_t bits) {   // 8256BCC0 / 8256BE68
    const uint32_t mode = (ld8(base, device + slot + 12178) & keep) | bits;
    set_mip(mode);
    st8(base, device + slot + 12178, uint8_t(mode));
  }
  void commit3() { st32(base, at + 12, w3); }
  void commit4() { st32(base, at + 16, w4); }
  void mark() { st64(base, device + 24, ld64(base, device + 24) | slot_bit(slot)); }
};
bool lod_min(Sampler& s, uint32_t v) {   // 8256C248
  const uint32_t tex = ld32(s.base, (s.slot + 3180) * 4 + s.device); bool hit = tex != 0;
  if (hit) { const uint32_t lim = (ld32(s.base, tex + 44) >> 6) & 15, m = lim < v ? lim : v; s.w4 = (s.w4 & ~0x3C0u) | ((m << 6) & 0x3C0u); }
  return hit;
}
bool lod_max(Sampler& s, uint32_t v) {   // 8256C1C8
  const uint32_t tex = ld32(s.base, (s.slot + 3180) * 4 + s.device); bool hit = tex != 0;
  if (hit) { const uint32_t lim = (ld32(s.base, tex + 44) >> 2) & 15, m = lim > v ? lim : v; s.w4 = (s.w4 & ~0x3Cu) | ((m << 2) & 0x3Cu); }
  return hit;
}
bool aniso_level(Sampler& s, uint32_t v) {   // 8256C008
  if (!(s.w4 & 0xC00)) return false;
  const uint32_t t = ld32(s.base, kAniso + v * 4), rot = (t << 25) | (t >> 7);
  s.w3 = (s.w3 & ~0x0E000000u) | (rot & 0x0E000000u);
  return true;
}
void lod_bias(PPCContext& ctx, Sampler& s, uint32_t bits) {   // 8256C128
  float f; std::memcpy(&f, &bits, 4);
  ctx.fpscr.disableFlushMode();
  const double v = double(float(double(f) * double(ldf(s.base, 0x82000B14u))));
  const int64_t n = std::isnan(v) ? INT64_MIN : v > double(INT64_MAX) ? INT64_MAX : v < double(INT64_MIN) ? INT64_MIN : v == double(INT64_MAX) ? INT64_MIN : int64_t(v);
  s.w4 = (s.w4 & ~0x003FF000u) | ((uint32_t(n) << 12) & 0x003FF000u);
}
// Aplica o bloco de amostrador (8258B960) com um único ciclo leitura/escrita do registro.
void apply_sampler(PPCContext& ctx, uint8_t* base, uint32_t block, uint64_t dev, uint64_t slot64) {
  const uint32_t device = uint32_t(dev), slot = uint32_t(slot64), count = ld32(base, block + 52);
  Sampler s(base, device, slot);
  s.filter_a(ld32(base, block)); s.filter_b(ld32(base, block + 4));
  s.mip_mode(0xFFFFFFFDu, ld32(base, block + 8) << 1); s.mip_mode(0xFFFFFFFEu, ld32(base, block + 12));
  s.w3 = (s.w3 & ~0x01800000u) | ((ld32(base, block + 16) << 23) & 0x01800000u);
  uint32_t w0 = ld32(base, s.at);
  w0 = (w0 & ~0x7FC00u) | ((ld32(base, block + 20) << 10) & 0x1C00u) | ((ld32(base, block + 24) << 13) & 0xE000u) | ((ld32(base, block + 28) << 16) & 0x70000u);
  const uint32_t a = ld32(base, block + 32), b = ld32(base, block + 36), c = ld32(base, block + 40), d = ld32(base, block + 44);
  lod_min(s, a); st8(base, device + slot + 12152, uint8_t(a));
  lod_max(s, b); st8(base, device + slot + 12126, uint8_t(b));
  aniso_level(s, c); st8(base, device + slot + 12100, uint8_t(c));
  lod_bias(ctx, s, d);
  const uint32_t w5 = (ld32(base, s.at + 20) & ~3u) | uint32_t(ld32(base, block + 48) != 0);
  st32(base, s.at, w0); s.commit3(); s.commit4(); st32(base, s.at + 20, w5); s.mark();
  ctx.r3.u64 = w5;
  for (uint32_t i = count, p = block + 56; i; --i, p += 8) {
    const uint32_t target = ld32(base, device + ld32(base, p) + 468);
    ctx.r3.u64 = dev; ctx.r4.u64 = slot64; ctx.r5.u64 = ld32(base, p + 4);
    call_indirect(ctx, base, target);
  }
}
// Devolve a referência antiga à fila do dispositivo. `word` é a palavra de pilha do quadro original
// (o bit mais alto dela nunca é inicializado pelo jogo e vai para a fila).
void release(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t old, uint32_t word) {
  if (!old) return;
  const uint32_t device = uint32_t(dev), fence = ld32(base, device + 10908);
  if (fence) { st32(base, old + 8, fence); return; }
  if (!(ld32(base, device + 10912) & ld32(base, old))) return;
  const uint32_t end = ld32(base, device + 13736);
  ctx.r3.u64 = ld32(base, device + 13732);
  if (ctx.r3.u32 >= end) { ctx.r3.u64 = dev; call_guest(ctx, base, sub_82574DB8); }
  const uint32_t tag = (ld32(base, word) & 0x80000000u) | ((old >> 2) & 0x3FFFFFFFu), at = ctx.r3.u32;
  st32(base, word, tag); st32(base, word + 4, ~0u);
  st64(base, at, (uint64_t(tag) << 32) | 0xFFFFFFFFu);
  st32(base, device + 13732, at + 8);
}
// Constantes padrão gravadas no shader: lista de cópias, depois lista de máscara/valor.
void load_defaults(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t block, uint32_t dirty) {
  const uint32_t device = uint32_t(dev);
  st64(base, device + dirty, ld64(base, device + dirty) & ~ld64(base, block));
  if (ld64(base, block + 8)) st64(base, device + 32, ld64(base, device + 32) | (1ull << 56));
  uint32_t cur = block + 20; const uint32_t end = ld32(base, block + 16) + cur;
  if (cur >= end) return;
  do { const uint32_t n = ld16(base, cur + 2); cur += 4; if (!n) break; cur += 4; } while (cur < end);
  if (cur >= end) return;
  do {
    const uint32_t head = ld32(base, cur), n = head & 0xFFFF; cur += 4;
    if (!n) break;
    ctx.r3.u64 = dev + 1152 + (head >> 16);
    if (n <= 32) {   // faixas curtas dominam; palavra a palavra, na ordem do original
      uint32_t to = ctx.r3.u32, from = cur;
      if (to - from >= n * 4 && from - to >= n * 4) { std::memcpy(base + to, base + from, n * 4); }
      else { ctx.r4.u64 = cur; ctx.r5.u64 = n * 4; call_guest(ctx, base, sub_825D3010); }
    } else { ctx.r4.u64 = cur; ctx.r5.u64 = n * 4; call_guest(ctx, base, sub_825D3010); }
    cur += n * 4;
  } while (cur < end);
  while (cur < end) {
    const uint32_t head = ld32(base, cur); uint32_t n = head & 0xFFFF, to = device + 1152 + (head >> 16); cur += 4;
    if (!n) return;
    do { st32(base, to, (ld32(base, to) & ld32(base, cur)) | ld32(base, cur + 4)); cur += 8; to += 4; n = (n - 2) & 0xFFFF; } while (n);
  }
}
void set_pixel_shader(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t shader) {   // 82570568
  const uint32_t device = uint32_t(dev);
  GuestFrame frame(ctx, base, 128);
  release(ctx, base, dev, ld32(base, device + 12868), frame.slot(80));
  st32(base, device + 12868, shader);
  st64(base, device + 16, ld64(base, device + 16) | 0x00120000u);
  if (!shader) return;
  const uint32_t block = ld32(base, shader + 60);
  if (block) load_defaults(ctx, base, dev, block + shader + 40, 8);
}
void set_vertex_shader(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t shader) {   // 82570728
  const uint32_t device = uint32_t(dev);
  GuestFrame frame(ctx, base, 128);
  if (shader) st64(base, device + 16, ld64(base, device + 16) | 0x00080000u);
  release(ctx, base, dev, ld32(base, device + 12872), frame.slot(80));
  const uint8_t flags = ld8(base, device + 10942);
  st32(base, device + 12872, shader);
  st8(base, device + 10942, flags & 0x7F);
  if (!shader || shader + 872 == 0) return;
  const uint32_t block = ld32(base, shader + 892);
  if (block) load_defaults(ctx, base, dev, block + shader + 872, 0);
}
void set_stream(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t stream, uint32_t buffer, uint32_t offset, uint32_t stride, uint64_t mask, uint32_t word) {   // 8256C6E0
  const uint32_t device = uint32_t(dev);
  if (buffer) {
    const uint32_t at = ld32(base, buffer + 24) + offset, size = ld32(base, buffer + 28);
    st32(base, device + (17 - stream + 222) * 8, (((at >> 20) + 512) & 0x1000u) + (at & 0x1FFFFFFFu));
    st32(base, device + (17 - stream) * 8 + 1780, size - offset);
    st64(base, device + 24, ld64(base, device + 24) | mask);
  }
  const uint32_t ref = device + (stream + 3159) * 4;
  release(ctx, base, dev, ld32(base, ref), word);
  st32(base, ref, buffer);
  const uint32_t words = stride >> 2;
  st8(base, device + stream + 12704, uint8_t(words));
  if (words && words != ld8(base, device + stream + 12008)) st64(base, device + 16, ld64(base, device + 16) | 0x00080000u);
}
void set_indices(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t buffer, uint32_t word) {   // 8256C800
  release(ctx, base, dev, ld32(base, uint32_t(dev) + 12612), word);
  st32(base, uint32_t(dev) + 12612, buffer);
}
void draw_group(PPCContext& ctx, uint8_t* base, uint32_t group, uint64_t dev) {   // 8258B850
  const uint32_t streams = ld32(base, group + 32); const uint64_t origin = ld32(base, group);
  GuestFrame frame(ctx, base, 144);
  ctx.r3.u64 = group;
  const uint32_t word = ctx.r1.u32 - 64;   // quadro de 8256C6E0
  if (streams) {
    GuestFrame inner(ctx, base, 144);
    for (uint32_t i = streams, p = group + 36; i; --i, p += 16) {
      const uint32_t stream = ld32(base, p);
      const uint64_t mask = srd(1ull << 63, uint32_t((((95 - stream) * 21846u) >> 16) + 32));
      ctx.r3.u64 = dev;
      set_stream(ctx, base, dev, stream, uint32_t(ld32(base, p + 8) + origin), ld32(base, p + 4), ld32(base, p + 12), mask, word);
    }
  }
  const uint32_t indices = ld32(base, group + 24);
  ctx.r3.u64 = dev;
  if (indices == ~0u) {
    ctx.r4.u64 = ld32(base, group + 8); ctx.r5.u64 = ld32(base, group + 12); ctx.r6.u64 = ld32(base, group + 16);
    call_guest(ctx, base, sub_82571508);
    return;
  }
  { GuestFrame inner(ctx, base, 128); set_indices(ctx, base, dev, uint32_t(indices + origin), inner.slot(80)); }
  ctx.r3.u64 = dev;
  ctx.r7.u64 = ld32(base, group + 16); ctx.r6.u64 = ld32(base, group + 12); ctx.r5.u64 = ld32(base, group + 20); ctx.r4.u64 = ld32(base, group + 8);
  call_guest(ctx, base, sub_825718F8);
}
// Constantes de um material: cada faixa limpa os bits "sujo" e vai para o gancho de captura.
void upload_runs(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t table, uint32_t stage) {
  uint32_t n;
  if (!table || !(n = ld32(base, table + 4), ld32(base, table), n)) return;
  uint32_t e = ld32(base, table); const uint32_t dirty = uint32_t(dev) + stage * 8;
  do {
    const uint32_t first = ld32(base, e + 12), count = ld32(base, e + 16);
    const uint64_t old = ld64(base, dirty);
    ctx.r7.u64 = ld32(base, e + 8); e += 20;
    st64(base, dirty, old & ~run_mask(first, count));
    ctx.r3.u64 = dev; ctx.r4.u64 = stage; ctx.r5.u64 = first; ctx.r6.u64 = count; ctx.r8.u64 = 0;
    call_guest(ctx, base, sub_8260C7D0);
  } while (--n);
}
void bind_textures(PPCContext& ctx, uint8_t* base, uint64_t dev, uint32_t table, uint32_t first) {
  if (!table) return;
  uint32_t n = ld32(base, table + 8), e = ld32(base, table + 4);
  if (!n) return;
  do {
    const uint64_t slot = uint64_t(ld32(base, e + 20)) + first;
    const uint32_t sampler = ld32(base, e + 16);
    ctx.r5.u64 = ld32(base, e + 12); e += 24;
    ctx.r3.u64 = dev; ctx.r4.u64 = slot; ctx.r6.u64 = srd(1ull << 63, uint32_t(slot + 32));
    call_guest(ctx, base, sub_8256F910);
    { GuestFrame inner(ctx, base, 144); apply_sampler(ctx, base, sampler, dev, slot); }
  } while (--n);
}
}  // namespace

NIER_DECOMP(sub_8256BBC0) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); s.filter_a(ctx.r5.u32); s.commit3(); s.commit4(); s.mark(); }
NIER_DECOMP(sub_8256BD68) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); s.filter_b(ctx.r5.u32); s.commit3(); s.commit4(); s.mark(); }
NIER_DECOMP(sub_8256BCC0) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); s.mip_mode(0xFFFFFFFDu, ctx.r5.u32 << 1); s.commit4(); s.mark(); }
NIER_DECOMP(sub_8256BE68) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); s.mip_mode(0xFFFFFFFEu, ctx.r5.u32); s.commit4(); s.mark(); }
NIER_DECOMP(sub_8256C008) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); if (aniso_level(s, ctx.r5.u32)) { s.commit3(); s.mark(); } st8(base, s.device + s.slot + 12100, ctx.r5.u8); }
NIER_DECOMP(sub_8256C128) { st32(base, ctx.r1.u32 + 36, ctx.r5.u32); Sampler s(base, ctx.r3.u32, ctx.r4.u32); lod_bias(ctx, s, ctx.r5.u32); s.commit4(); s.mark(); }
NIER_DECOMP(sub_8256C1C8) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); if (lod_max(s, ctx.r5.u32)) { s.commit4(); s.mark(); } st8(base, s.device + s.slot + 12126, ctx.r5.u8); }
NIER_DECOMP(sub_8256C248) { Sampler s(base, ctx.r3.u32, ctx.r4.u32); if (lod_min(s, ctx.r5.u32)) { s.commit4(); s.mark(); } st8(base, s.device + s.slot + 12152, ctx.r5.u8); }
NIER_DECOMP(sub_8258B960) { GuestFrame f(ctx, base, 144); apply_sampler(ctx, base, ctx.r3.u32, ctx.r4.u64, ctx.r5.u64); }
NIER_DECOMP(sub_8256C6E0) { GuestFrame f(ctx, base, 144); set_stream(ctx, base, ctx.r3.u64, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u64, f.slot(80)); }
NIER_DECOMP(sub_8256C800) { GuestFrame f(ctx, base, 128); set_indices(ctx, base, ctx.r3.u64, ctx.r4.u32, f.slot(80)); }
NIER_DECOMP(sub_8258B850) { draw_group(ctx, base, ctx.r3.u32, ctx.r4.u64); }
NIER_DECOMP(sub_82570568) { set_pixel_shader(ctx, base, ctx.r3.u64, ctx.r4.u32); }
NIER_DECOMP(sub_82570728) { set_vertex_shader(ctx, base, ctx.r3.u64, ctx.r4.u32); }
NIER_DECOMP(sub_825FA150) {   // desenha o grupo de uma malha
  const uint32_t group = ld32(base, ctx.r3.u32 + 20); const uint64_t dev = ctx.r4.u64;
  if (!group) return;
  GuestFrame f(ctx, base, 112);
  st32(base, uint32_t(dev) + 11992, ld32(base, group + 28) + ld32(base, group));
  st64(base, uint32_t(dev) + 16, ld64(base, uint32_t(dev) + 16) | 0x00080000u);
  draw_group(ctx, base, group, dev);
}
NIER_DECOMP(sub_825FA2A0) {   // troca de material: aplica só o que difere do anterior
  const uint32_t now = ctx.r3.u32, old = ctx.r5.u32, pass = ld32(base, now + 8); const uint64_t dev = ctx.r4.u64;
  uint32_t vs = ld32(base, pass + 36), ps = ld32(base, pass + 40), extra = ld32(base, pass + 44); bool no_ps = ps == 0;
  if (old) {
    const uint32_t before = ld32(base, old + 8);
    const uint32_t ovs = ld32(base, before + 36), ops = ld32(base, before + 40), oex = ld32(base, before + 44);
    if (ovs == vs) vs = 0;
    if (ops == ps) { ps = 0; no_ps = false; }
    if (oex == extra) extra = 0;
  }
  GuestFrame f(ctx, base, 144);
  if (vs) { ctx.r3.u64 = dev; set_vertex_shader(ctx, base, dev, vs); }
  if (ps || no_ps) { ctx.r3.u64 = dev; set_pixel_shader(ctx, base, dev, ps); }
  if (extra) { ctx.r3.u64 = extra; ctx.r4.u64 = dev; call_guest(ctx, base, sub_8258B910); }
  const uint32_t runs_v = ld32(base, now + 12), runs_p = ld32(base, now + 20);
  uint32_t tex_v = ld32(base, now + 16), tex_p = ld32(base, now + 24);
  if (old) {
    const uint32_t a = ld32(base, old + 16), b = ld32(base, old + 24);
    ctx.r3.u64 = uint64_t(tex_p) - b;   // resto que o original deixa em r3 quando nada mais é chamado
    if (a == tex_v) tex_v = 0;
    if (b == tex_p) tex_p = 0;
  }
  upload_runs(ctx, base, dev, runs_v, 0); upload_runs(ctx, base, dev, runs_p, 1);
  bind_textures(ctx, base, dev, tex_v, 16); bind_textures(ctx, base, dev, tex_p, 0);
}
NIER_DECOMP(sub_825AA480) {   // faixa de constantes do pixel shader
  ctx.r7.u64 = run_mask(ctx.r4.u32, ctx.r6.u32); ctx.r3.u64 = ld32(base, ld32(base, ctx.r3.u32)); call_guest(ctx, base, sub_82570408);
}
NIER_DECOMP(sub_8256AFE8) {
  const uint32_t d = ctx.r3.u32, v = ctx.r4.u32, on = ld32(base, d + 12616) ? v : 0, w = ld32(base, d + 10460);
  st32(base, d + 12036, v); st32(base, d + 10460, (w & ~15u) | (on & 15u)); st64(base, d + 16, ld64(base, d + 16) | (1ull << 37));
}
namespace {
int32_t max32(int32_t a, int32_t b) { return a > b ? a : b; }
int32_t min32(int32_t a, int32_t b) { return a < b ? a : b; }
void scissor(PPCContext& ctx, uint8_t* base, uint32_t d, uint32_t rect) {   // 8256C5E8
  const uint32_t x = fctiwz(ldf(base, d + 12824)), w = fctiwz(ldf(base, d + 12832)), h = fctiwz(ldf(base, d + 12836)), y = fctiwz(ldf(base, d + 12828));
  const uint32_t l = ld32(base, rect), t = ld32(base, rect + 4), r = ld32(base, rect + 8), b = ld32(base, rect + 12), on = ld32(base, d + 12032);
  st32(base, d + 12852, l); st32(base, d + 12856, t); st32(base, d + 12860, r); st32(base, d + 12864, b);
  uint64_t x0 = x, y0 = y, x1 = uint64_t(w) + x, y1 = uint64_t(h) + y;
  if (on) { if (int32_t(x0) <= int32_t(l)) x0 = l; if (int32_t(y0) <= int32_t(t)) y0 = t; if (int32_t(x1) >= int32_t(r)) x1 = r; if (int32_t(y1) >= int32_t(b)) y1 = b; }
  const uint32_t tl = ld32(base, d + 10436), br = ld32(base, d + 10440);
  st32(base, d + 10436, (tl & 0x80008000u) | ((uint32_t(y0) << 16) & 0x7FFF0000u) | (uint32_t(x0) & 0x7FFFu));
  st32(base, d + 10440, (br & 0x80008000u) | ((uint32_t(y1) << 16) & 0x7FFF0000u) | (uint32_t(x1) & 0x7FFFu));
  ctx.r4.u64 = x0; ctx.r5.u64 = y0; ctx.r6.u64 = x1; ctx.r7.u64 = y1;
  call_guest(ctx, base, sub_8256A030);
}
}  // namespace
NIER_DECOMP(sub_8256C5E8) { GuestFrame f(ctx, base, 128); scissor(ctx, base, ctx.r3.u32, ctx.r4.u32); }
NIER_DECOMP(sub_8256CC08) {   // viewport
  const uint32_t d = ctx.r3.u32, rt = ld32(base, d + 12616), src = rt ? rt : ld32(base, d + 12632);
  if (!src) return;
  const uint8_t fl = ld8(base, d + 10940);
  bool full = fl & 0x10;
  if (!full && (fl & 0x20)) {
    const uint32_t ds = ld32(base, d + 12632), r1 = ld32(base, d + 12620), r2 = ld32(base, d + 12624), r3 = ld32(base, d + 12628);
    full = (ld32(base, d + 12904) == rt || !rt) && (ld32(base, d + 12908) == r1 || !r1) && (ld32(base, d + 12912) == r2 || !r2) &&
           (ld32(base, d + 12916) == r3 || !r3) && (ld32(base, d + 12920) == ds || !ds);
  }
  uint32_t width, height;
  if (full) { width = ld32(base, d + 13356); height = ld32(base, d + 13360); }
  else { const uint32_t s = ld32(base, src + 36); width = ((s >> 18) & 0x3FFF) + 1; height = ((s >> 3) & 0x7FFF) + 1; }
  ctx.fpscr.disableFlushMode();
  const double fx = ctx.f1.f64, fy = ctx.f2.f64, zn = ctx.f5.f64, zf = ctx.f6.f64;
  const uint32_t x = fctiwz(fx), y = fctiwz(fy), right = fctiwz(ctx.f3.f64) + x, bottom = fctiwz(ctx.f4.f64) + y;
  int32_t w = int32_t(uint32_t(min32(int32_t(right), int32_t(width))) - x), h = int32_t(uint32_t(min32(int32_t(bottom), int32_t(height))) - y);
  if (w < 0 || h < 0) w = h = 0;
  const double fw = double(float(double(int64_t(w)))), fh = double(float(double(int64_t(h))));
  stf(base, d + 12824, float(fx)); stf(base, d + 12828, float(fy)); stf(base, d + 12840, float(zn)); stf(base, d + 12844, float(zf));
  stf(base, d + 12836, float(fh)); st32(base, d + 12848, 0); stf(base, d + 12832, float(fw));
  GuestFrame f(ctx, base, 160);
  ctx.r4.u64 = ctx.r3.u64 + 12852;
  { GuestFrame in(ctx, base, 128); scissor(ctx, base, d, d + 12852); }
  ctx.fpscr.disableFlushMode();
  const double k = ldf(base, 0x82039C48u), hw = double(float(fw * k)), hh = double(float(fh * k));
  stf(base, d + 10520, float(zf - zn)); stf(base, d + 10524, float(zn)); stf(base, d + 10504, float(hw)); stf(base, d + 10508, float(hw + fx));
  stf(base, d + 10512, float(-hh)); stf(base, d + 10516, float(hh + fy));
  st64(base, d + 16, ld64(base, d + 16) | 0x07E00000u);
}
namespace {
// Classes de bloco por formato, em máscaras de 64 bits (1x1 para o resto).
constexpr uint64_t bits(std::initializer_list<int> l) { uint64_t m = 0; for (int b : l) m |= 1ull << b; return m; }
constexpr uint64_t kWide2 = bits({11, 12, 40}), kWide4 = bits({39, 44}), kBlock4 = bits({18, 19, 20, 49, 51, 52, 53, 58, 59, 60, 61});
uint32_t block_w(uint32_t f) { return f > 63 ? 1 : 1 + uint32_t((kWide2 >> f) & 1) + 3 * uint32_t(((kWide4 | kBlock4) >> f) & 1); }
uint32_t block_h(uint32_t f) { return f > 63 ? 1 : 1 + 3 * uint32_t((kBlock4 >> f) & 1); }
}  // namespace
NIER_DECOMP(sub_8256DD08) { const uint32_t f = ctx.r3.u32, pw = ctx.r4.u32, ph = ctx.r5.u32; st32(base, pw, block_w(f)); st32(base, ph, block_h(f)); }
NIER_DECOMP(sub_8256DE28) {   // dimensões alinhadas e bytes de uma superfície
  const uint32_t f = ctx.r7.u32, bpp = ctx.r6.u32, dim = ctx.r8.u32, pw = ctx.r3.u32, ph = ctx.r4.u32, pd = ctx.r5.u32;
  const uint32_t bw = block_w(f), bh = block_h(f);
  uint32_t columns = 32;
  if (ctx.r9.u32 == 0) { const uint32_t bytes = (bw * bh * bpp) >> 3; if (bytes && bytes < 8) columns = 256 / bytes; }
  const uint32_t rows = dim ? 32 : 1, layers = dim == 2 ? 4 : 1, aw = bw * columns, ah = bh * rows;
  st32(base, pw, (ld32(base, pw) + aw - 1) & ~(aw - 1));
  st32(base, ph, (ld32(base, ph) + ah - 1) & ~(ah - 1));
  const uint32_t d = (ld32(base, pd) + layers - 1) & ~(layers - 1);
  st32(base, pd, d);
  const uint32_t h = ld32(base, ph), slice = ((ld32(base, pw) * bpp) >> 3) * h;
  if (dim == 2) ctx.r3.u64 = (slice * d + 4095) & ~4095u;
  else ctx.r3.s64 = int64_t(int32_t((slice + 4095) & ~4095u)) * int32_t(d);
}
NIER_VERIFY_SPEC(sub_8256BBC0, 0x8256BBC0, "r3=ptr r4=range:0..31 r5=int");
NIER_VERIFY_SPEC(sub_8256BD68, 0x8256BD68, "r3=ptr r4=range:0..31 r5=int");
NIER_VERIFY_SPEC(sub_8256BCC0, 0x8256BCC0, "r3=ptr r4=range:0..31 r5=int");
NIER_VERIFY_SPEC(sub_8256BE68, 0x8256BE68, "r3=ptr r4=range:0..31 r5=int");
NIER_VERIFY_SPEC(sub_8256C008, 0x8256C008, "r3=ptr r4=range:0..31 r5=range:0..16");
NIER_VERIFY_SPEC(sub_8256C128, 0x8256C128, "r3=ptr r4=range:0..31 r5=int");
NIER_VERIFY_SPEC(sub_8256C1C8, 0x8256C1C8, "r3=ptr r4=range:0..31 r5=u8");
NIER_VERIFY_SPEC(sub_8256C248, 0x8256C248, "r3=ptr r4=range:0..31 r5=u8");
NIER_VERIFY_SPEC(sub_8258B960, 0x8258B960, "fixture=draw_setup callargs=3");
NIER_VERIFY_SPEC(sub_8256C6E0, 0x8256C6E0, "fixture=draw_setup");
NIER_VERIFY_SPEC(sub_8256C800, 0x8256C800, "fixture=draw_setup");
NIER_VERIFY_SPEC(sub_8258B850, 0x8258B850, "fixture=draw_setup");
NIER_VERIFY_SPEC(sub_82570568, 0x82570568, "fixture=draw_setup");
NIER_VERIFY_SPEC(sub_82570728, 0x82570728, "fixture=draw_setup");
NIER_VERIFY_SPEC(sub_825FA150, 0x825FA150, "fixture=draw_setup");
// callargs=2: 8258B910 chama (dispositivo, valor); o r5 que sobra não é argumento. O r5 dos ajustes é provado em 8258B960.
NIER_VERIFY_SPEC(sub_825FA2A0, 0x825FA2A0, "fixture=draw_setup callargs=2");
NIER_VERIFY_SPEC(sub_825AA480, 0x825AA480, "r3=ptr r4=range:0..255 r5=ptr r6=range:0..64 @r3.0.0=ptr");
NIER_VERIFY_SPEC(sub_8256AFE8, 0x8256AFE8, "r3=ptr r4=int");
NIER_VERIFY_SPEC(sub_8256C5E8, 0x8256C5E8, "r3=ptr r4=ptr fixture=draw_setup");
NIER_VERIFY_SPEC(sub_8256CC08, 0x8256CC08, "fixture=draw_setup r3=ptr f1=f32:4000..4000 f2=f32:4000..4000 f3=f32:4000..4000 f4=f32:4000..4000 f5=f32 f6=f32");
NIER_VERIFY_SPEC(sub_8256DD08, 0x8256DD08, "r3=range:0..64 r4=ptr r5=ptr");
NIER_VERIFY_SPEC(sub_8256DE28, 0x8256DE28, "r3=ptr r4=ptr r5=ptr r6=range:0..128 r7=range:0..64 r8=range:0..3 r9=range:0..1");
