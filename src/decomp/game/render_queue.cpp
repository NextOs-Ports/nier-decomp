// Fila de objetos visíveis de um passe: inserção, projeção das caixas, ordenação por profundidade.
#include "particle_math.h"
#include <bit>
using namespace nier::particle;
DECLARE_REX_FUNC(sub_82184A10); DECLARE_REX_FUNC(sub_821027C8); DECLARE_REX_FUNC(sub_825D1F10);
namespace {
[[noreturn]] void panic(PPCContext& ctx, uint8_t* base, uint32_t message) {
  ctx.r3.s64 = int32_t(message); call_guest(ctx, base, sub_821027C8);
  for (;;) asm volatile("");
}
Vector splat(Vector v, int lane) { return lane == 0 ? simde_mm_shuffle_ps(v, v, 255) : lane == 1 ? simde_mm_shuffle_ps(v, v, 170) : lane == 2 ? simde_mm_shuffle_ps(v, v, 85) : simde_mm_shuffle_ps(v, v, 0); }
Vector yzx(Vector v) { return simde_mm_shuffle_ps(v, v, 0x9C); }
Vector zxy(Vector v) { return simde_mm_shuffle_ps(v, v, 0x78); }
Vector mul(Vector a, Vector b) { return simde_mm_mul_ps(a, b); }
Vector plus(Vector a, Vector b) { return simde_mm_add_ps(a, b); }
Vector minus(Vector a, Vector b) { return simde_mm_sub_ps(a, b); }
Vector sign() { return simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000u))); }
Vector nmsub(Vector a, Vector b, Vector c) { return simde_mm_xor_ps(minus(mul(a, b), c), sign()); }
Vector vec(float x, float y, float z, float w) { return simde_mm_set_ps(x, y, z, w); }
struct Matrix { Vector r[4]; };
Matrix load_matrix(const uint8_t* base, uint32_t a) { return {{load(base, a), load(base, a + 16), load(base, a + 32), load(base, a + 48)}}; }
Vector row(const Matrix& m, Vector v) { return plus(plus(mul(m.r[2], splat(v, 2)), mul(m.r[0], splat(v, 0))), plus(mul(m.r[3], splat(v, 3)), mul(m.r[1], splat(v, 1)))); }
float lane(Vector v, int n) { return simde_mm_cvtss_f32(splat(v, n)); }
// Rotação de um vetor pelo quatérnio, na ordem de operações do VMX, já em módulo e com w = 0.
Vector rotated(Vector q, Vector w, Vector e) {
  const Vector t = nmsub(zxy(q), yzx(e), plus(mul(yzx(q), zxy(e)), mul(w, e)));
  const Vector d = plus(mul(t, w), mul(simde_mm_dp_ps(q, e, 0xEF), q));
  const Vector r = plus(mul(zxy(t), yzx(q)), nmsub(yzx(t), zxy(q), d));
  return simde_mm_andnot_ps(sign(), zero_w(r));
}
Vector pick(Vector a, Vector b, int bit) { return bit == 8 ? simde_mm_blend_ps(a, b, 8) : bit == 4 ? simde_mm_blend_ps(a, b, 4) : simde_mm_blend_ps(a, b, 2); }
void list_insert(uint8_t* base, uint32_t where, uint32_t node) {   // 8258C360
  if (where == node) return;
  const uint32_t next = ld32(base, node), prev = ld32(base, node + 4);
  st32(base, prev, next); st32(base, next + 4, prev);
  const uint32_t before = ld32(base, where + 4);
  st32(base, before, node); st32(base, node + 4, before); st32(base, node, where); st32(base, where + 4, node);
}
// Comb sort da lista ligada. O original percorre `passo` elos por varredura; aqui a mesma sequência de
// comparações e trocas roda num vetor compacto (nó, chave) e os elos são gravados uma vez, no fim.
constexpr uint32_t kMaxNodes = 1024;
bool sort_compact(uint8_t* base, uint32_t first, uint32_t last, uint32_t begin, uint32_t end) {
  struct Item { uint32_t node; float key; };
  Item item[kMaxNodes];
  uint32_t n = 0, prev = ld32(base, begin + 4), p = begin;
  const uint32_t head = prev;
  while (p != end) {   // só listas bem formadas; o resto segue pelo caminho literal
    if (n == kMaxNodes || ld32(base, p + 8) != p || ld32(base, p + 4) != prev) return false;
    item[n++] = {p, ldf(base, p + 12)};
    prev = p; p = ld32(base, p);
  }
  if (ld32(base, end + 8) != end || ld32(base, end + 4) != prev || ld32(base, head) != begin) return false;
  if (first - end < 8 || end - first < 8 || first == last) return false;
  st32(base, first + 4, head);
  if (n <= 1) return true;
  uint32_t gap = n, stop = n; bool dirty = true, any = false;
  do {
    gap = gap * 10 / 13;
    if (gap == 0) { gap = 1; --stop; dirty = false; }
    else if (gap == 1) dirty = false;
    else if (gap == 9 || gap == 10) gap = 11;
    // gap < n sempre e o fim só recua com gap == 1, então `<` equivale ao `!=` do original.
    for (uint32_t i = 0, j = gap; j < stop; ++i, ++j) {
      if (item[j].key < item[i].key) { std::swap(item[i], item[j]); dirty = any = true; }
    }
  } while (dirty);
  st32(base, last + 4, stop == n ? end : item[stop].node);
  if (any) {
    uint32_t before = head;
    for (uint32_t i = 0; i < n; ++i) { st32(base, before, item[i].node); st32(base, item[i].node + 4, before); before = item[i].node; }
    st32(base, before, end); st32(base, end + 4, before);
  }
  return true;
}
void sort_literal(uint8_t* base, uint32_t first, uint32_t last, uint32_t n) {
  const uint32_t begin = ld32(base, first + 4);
  st32(base, first + 4, ld32(base, begin + 4));
  if (n <= 1) return;
  uint32_t gap = n; bool dirty = true;
  do {
    gap = gap * 10 / 13;
    if (gap == 0) { gap = 1; st32(base, last + 4, ld32(base, ld32(base, last + 4) + 4)); dirty = false; }
    else if (gap == 1) dirty = false;
    else if (gap == 9 || gap == 10) gap = 11;
    uint32_t a = ld32(base, first + 4), b = ld32(base, a);
    for (uint32_t k = gap + 1; k; --k) a = ld32(base, a);
    while (ld32(base, a + 8) != ld32(base, ld32(base, last + 4) + 8)) {
      const uint32_t obj = ld32(base, a + 8);
      if (ldf(base, obj + 12) < ldf(base, ld32(base, b + 8) + 12)) {
        const uint32_t next = ld32(base, a);
        list_insert(base, b, obj);
        list_insert(base, next, ld32(base, b + 8));
        std::swap(a, b); dirty = true;
      }
      a = ld32(base, a); b = ld32(base, b);
    }
  } while (dirty);
}
void sort_list(uint8_t* base, uint32_t first, uint32_t last) {
  const uint32_t begin = ld32(base, first + 4), end = ld32(base, last + 4);
  if (sort_compact(base, first, last, begin, end)) return;
  const uint32_t stop = ld32(base, end + 8);
  uint32_t n = 0;
  for (uint32_t p = begin; ld32(base, p + 8) != stop; p = ld32(base, p)) ++n;
  sort_literal(base, first, last, n);
}
}  // namespace

NIER_DECOMP(sub_8259CD20) { sort_list(base, ctx.r4.u32, ctx.r5.u32); }

NIER_DECOMP(sub_8259CCE8) {   // esvazia a fila: 1024 nós soltos, sentinela e três matrizes identidade
  const uint32_t q = ctx.r3.u32;
  for (uint32_t i = 0, p = q; i <= 1024; ++i, p += 32) { const uint32_t be = __builtin_bswap32(p); const uint64_t two = (uint64_t(be) << 32) | be; std::memcpy(base + p, &two, 8); std::memcpy(base + p + 8, &be, 4); }
  st32(base, q + 32780, 0); st32(base, q + 32784, 0);
  for (uint32_t m : {32800u, 32864u, 32928u}) {
    const uint32_t at = (q + m) & ~15u;
    std::memset(base + at, 0, 64);
    for (uint32_t k = 0; k < 4; ++k) st32(base, at + 20 * k, 0x3F800000u);
  }
}

NIER_DECOMP(sub_8259C818) {   // acrescenta um objeto à fila
  const uint32_t q = ctx.r3.u32, n = ld32(base, q + 32780), obj = ctx.r4.u32, e = (n << 5) + q, head = q + 32768;
  if (int32_t(n) >= 1024) { GuestFrame f(ctx, base, 96); panic(ctx, base, 0x820A00A4u); }
  st32(base, e + 16, obj); st32(base, e + 20, obj); st32(base, e + 24, ctx.r6.u32); st32(base, e + 28, ctx.r5.u32);
  list_insert(base, head, e);
  st32(base, q + 32780, ld32(base, q + 32780) + 1);
  ctx.r3.u64 += 32768;
}

// Projeta a caixa de cada objeto e ordena por profundidade. As linhas 0–2 de (T·A)·B e o quatérnio
// delas não dependem do objeto (T só muda na linha 3): o original os recalcula por item.
NIER_DECOMP(sub_8259CE88) {
  const uint32_t q = ctx.r3.u32, counter = q + 32780;
  if (!ld32(base, counter)) return;
  GuestFrame frame(ctx, base, 240);
  ctx.fpscr.enableFlushMode();
  const Matrix a = load_matrix(base, q + 32928), b = load_matrix(base, q + 32800);
  Matrix p = load_matrix(base, q + 32864);
  const uint32_t tmp = (ctx.r1.u32 + 112) & ~15u;
  for (int k = 0; k < 3; ++k) {
    const Vector t = k == 0 ? vec(1, 0, 0, 0) : k == 1 ? vec(0, 1, 0, 0) : vec(0, 0, 1, 0);
    store(base, tmp + 16 * k, zero_w(row(b, row(a, t))));
  }
  const uint64_t r3 = ctx.r3.u64;
  ctx.r3.u64 = tmp + 64; ctx.r4.u64 = tmp;
  call_guest(ctx, base, sub_82184A10);
  const Vector quat = load(base, tmp + 64), half_k = load(base, 0x82017FF0u), qw = splat(quat, 3), one = simde_mm_set1_ps(1.f);
  const Vector unit_w = load(base, 0x820007B0u);
  uint32_t i = 0, item = q;
  do {
    const uint32_t model = ld32(base, ld32(base, item + 16) + 24), box = model ? model + 32 : 0;
    ctx.fpscr.enableFlushMode();
    const Vector lo = load(base, box), hi = load(base, box + 16);
    const Vector ext = zero_w(mul(minus(hi, lo), half_k));
    const Vector centre = simde_mm_blend_ps(plus(lo, ext), one, 1);
    const Vector pos = zero_w(row(b, row(a, centre)));
    const Vector neg = zero_w(simde_mm_xor_ps(ext, sign()));
    Vector m = simde_mm_max_ps(rotated(quat, qw, ext), rotated(quat, qw, pick(ext, neg, 8)));
    m = simde_mm_max_ps(m, rotated(quat, qw, pick(ext, neg, 4)));
    m = simde_mm_max_ps(m, rotated(quat, qw, pick(ext, neg, 2)));
    const Vector mn = simde_mm_blend_ps(minus(pos, m), unit_w, 1), mx = simde_mm_blend_ps(plus(pos, m), unit_w, 1);
    // Cantos da face próxima, para a área na tela.
    const Vector c1 = simde_mm_blend_ps(mx, one, 1), c2 = simde_mm_blend_ps(simde_mm_blend_ps(mn, mx, 2), one, 1);
    const Vector h1 = row(p, c1), h2 = row(p, c2);
    const Vector w1 = splat(h1, 3), w2 = splat(h2, 3), e1 = simde_mm_div_ps(one, w1), e2 = simde_mm_div_ps(one, w2);
    const Vector s1 = mul(h1, e1), s2 = mul(h2, e2);
    const Vector n1 = plus(mul(nmsub(w1, e1, one), s1), s1), n2 = plus(mul(nmsub(w2, e2, one), s2), s2);
    const Vector d = minus(n2, n1);
    const float area = std::fabs(lane(d, 0) * lane(d, 1));
    // Profundidade do canto oposto (min).
    const Vector f = row(p, mn), fw = splat(f, 3), fe = simde_mm_div_ps(one, fw), fz = mul(splat(f, 2), fe);
    const float depth = simde_mm_cvtss_f32(plus(mul(nmsub(fw, fe, one), fz), fz));
    ctx.fpscr.disableFlushMode();
    const uint32_t alt = ld32(base, item + 24);
    stf(base, item + 12, depth);
    if (alt && area < ldf(base, q + 32992)) st32(base, item + 16, alt);
    ++i; item += 32;
  } while (i < ld32(base, counter));
  const uint32_t head = q + 32768, first = ctx.r1.u32 + 96, last = ctx.r1.u32 + 88;
  st32(base, last + 4, head); st32(base, first + 4, ld32(base, head));
  sort_list(base, first, last);
  ctx.r3.u64 = r3 + 32768;
  const uint32_t n = ld32(base, counter);
  st32(base, q + 32784, n);
  const float far_ = ldf(base, 0x82039B74u);
  for (uint32_t k = 0; k < n; ++k) if (!(ldf(base, q + 12 + 32 * k) < far_)) { st32(base, q + 32784, k); break; }
}
NIER_VERIFY_SPEC(sub_8259CD20, 0x8259CD20, "fixture=render_queue");
NIER_VERIFY_SPEC(sub_8259CCE8, 0x8259CCE8, "r3=image:0x40008000..0x40060000");
NIER_VERIFY_SPEC(sub_8259C818, 0x8259C818, "fixture=render_queue");
NIER_VERIFY_SPEC(sub_8259CE88, 0x8259CE88, "fixture=render_queue nan=payload");
