// Reverb do XAudio (XDK 9328) em blocos: sub_824E1800 chama o passo completo (sub_824F5EF0: pré-atraso, cinco
// passa-tudo, nove combs e a matriz de mistura) uma vez por amostra, e cada passo relia do guest (big-endian) os
// ~150 campos de estado e coeficientes. Aqui o laço inteiro roda com o estado em variáveis locais e grava tudo de volta
// no fim do bloco. A aritmética é a mesma da reconstrução verificada (src/decomp/xdk/audio_comb.cpp): cada operação
// em double arredondada a float, fma em double arredondada a float; os estados guardados como float continuam float.
// Prova: tests/audio_reverb_block_test.cpp compara a memória inteira, byte a byte, com o passo amostra a amostra.
// NIER_REVERB_BLOCK=0 volta ao código traduzido original.
#ifndef NIER_REVERB_TEST
#include "generated/default/nier_pch.h"
#endif
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#ifndef NIER_REVERB_TEST
extern "C" void __imp__sub_824E1800(PPCContext&, uint8_t*);
#endif

namespace nier::reverb {
namespace {
inline uint32_t ld32(const uint8_t* b, uint32_t a) { uint32_t v; std::memcpy(&v, b + a, 4); return __builtin_bswap32(v); }
inline float ldf(const uint8_t* b, uint32_t a) { uint32_t v = ld32(b, a); float f; std::memcpy(&f, &v, 4); return f; }
inline void st32(uint8_t* b, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(b + a, &v, 4); }
inline void stf(uint8_t* b, uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); st32(b, a, v); }
inline double rf(double v) { return static_cast<double>(static_cast<float>(v)); }
// Produto ou soma de dois valores float arredondado a float: calcular em double e arredondar dá o mesmo resultado que a
// operação direta em float (53 >= 2*24+2 bits; arredondamento duplo inócuo), então o caminho rápido usa float e
// economiza as conversões no A35. As fma continuam em double (a soma em double é que define o resultado).
inline double mul(double a, double b) { return double(float(a) * float(b)); }
inline double fmadds(double a, double b, double c) { return rf(a * b + c); }
inline double fmsubs(double a, double b, double c) { return rf(a * b - c); }
inline double fnmsubs(double a, double b, double c) { return rf(-(a * b - c)); }

constexpr uint32_t kPreGain = 0x8276F8B8, kMixA = 0x820216F8, kMixB = 0x8200EE60, kMixC = 0x8201FD9C,
                   kMixD = 0x8203B0E0, kMixE = 0x8201AD84, kMixF = 0x820210C0, kMixG = 0x82089664, kMixH = 0x82019C30;

struct Ring {  // pré-atraso e passa-tudo: +4 anel, +12 atraso, +16 posição, +20 máscara; coeficientes fora
  uint32_t at, buf, delay, index, mask;
  void load(const uint8_t* b, uint32_t a) { at = a; buf = ld32(b, a + 4); delay = ld32(b, a + 12); index = ld32(b, a + 16); mask = ld32(b, a + 20); }
};
struct Comb {
  uint32_t s, ring, delay, index, mask;
  float lp2, lp1, ap1, ap0;         // estados guardados como float (+156 +152 +88 +84)
  double b0, b1, b2, a1, a2, scale; // coeficientes; scale = rf(ganho(+40) * (+28)), igual em toda amostra
  void load(const uint8_t* b, uint32_t a) {
    s = a; ring = ld32(b, a + 4); delay = ld32(b, a + 12); index = ld32(b, a + 16); mask = ld32(b, a + 20);
    lp2 = ldf(b, a + 156); lp1 = ldf(b, a + 152); ap1 = ldf(b, a + 88); ap0 = ldf(b, a + 84);
    b0 = ldf(b, a + 116); b1 = ldf(b, a + 120); b2 = ldf(b, a + 124); a1 = ldf(b, a + 52); a2 = ldf(b, a + 56);
    scale = rf(double(ldf(b, a + 40)) * double(ldf(b, a + 28)));
  }
  // um passo; devolve a amostra atrasada lida (igual a combStep de audio_comb.cpp)
  inline double step(uint8_t* b, double input) {
    const uint32_t read_pos = ((index - delay) + 1) & mask;
    const double lp_prev2 = lp2, lp_prev1 = lp1, ap_prev1 = ap1, ap_prev0 = ap0;
    const double delayed = ldf(b, ring + read_pos * 4);
    const double acc1 = fmadds(b0, delayed, double(float(b2) * float(lp_prev2)));
    lp2 = float(lp_prev1); lp1 = float(delayed); ap1 = float(ap_prev0);
    const double acc2 = fmadds(b1, lp_prev1, acc1);
    const double acc3 = fnmsubs(a2, ap_prev1, acc2);
    const double out = fnmsubs(a1, ap_prev0, acc3);
    ap0 = float(out);
    const double scaled = double(float(scale) * float(out));
    index = (index + 1) & mask;
    stf(b, ring + index * 4, float(scaled) + float(input));
    return delayed;
  }
  void store(uint8_t* b) const {
    stf(b, s + 156, lp2); stf(b, s + 152, lp1); stf(b, s + 88, ap1); stf(b, s + 84, ap0); st32(b, s + 16, index);
  }
};
}  // namespace

// Roda `count` amostras do reverb de `st`. constInput: usa `input` em toda amostra; senão lê a entrada de out0[i].
void Block(uint8_t* b, uint32_t st, uint32_t out0, uint32_t out1, uint32_t out2, uint32_t out3, uint32_t count,
           bool constInput, double input) {
  Ring pre, r[5];
  pre.load(b, st + 1828);
  static constexpr uint32_t kAp[5] = {1648, 1684, 1720, 1756, 1792};
  for (int k = 0; k < 5; ++k) r[k].load(b, st + kAp[k]);
  const double preGain = mul(ldf(b, st + 1860), ldf(b, kPreGain));
  const double k1 = ldf(b, st + 1676), g1 = ldf(b, st + 1680), k2 = ldf(b, st + 1712), g2 = ldf(b, st + 1716);
  const double k3 = ldf(b, st + 1748), g3 = ldf(b, st + 1752), k4 = ldf(b, st + 1784), g4 = ldf(b, st + 1788);
  const double k5 = ldf(b, st + 1820), g5 = ldf(b, st + 1824);
  Comb c[9];
  for (int k = 0; k < 9; ++k) c[k].load(b, st + 28 + 180 * k);
  const double mA = ldf(b, kMixA), mB = ldf(b, kMixB), mC = ldf(b, kMixC), mD = ldf(b, kMixD);
  const double mE = ldf(b, kMixE), mF = ldf(b, kMixF), mG = ldf(b, kMixG), mH = ldf(b, kMixH);
  auto apStep = [&](Ring& q, double k, double x) {  // grava k*atrasado + x; devolve o atrasado
    const uint32_t w = (q.index + 1) & q.mask, rd = (q.index - q.delay + 1) & q.mask;
    const double d = ldf(b, q.buf + rd * 4);
    q.index = w;
    stf(b, q.buf + w * 4, float(fmadds(k, d, x)));
    return d;
  };
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t o = 4 * i;
    const double in = constInput ? input : double(ldf(b, out0 + o));
    const uint32_t pre_w = (pre.index + 1) & pre.mask, pre_r = (pre.index - pre.delay + 1) & pre.mask;
    const double x0 = ldf(b, pre.buf + pre_r * 4);
    pre.index = pre_w;
    stf(b, pre.buf + pre_w * 4, float(mul(preGain, in)));
    const double d1 = apStep(r[0], k1, x0);
    const double x1 = fmsubs(g1, d1, mul(k1, x0));
    const double d2 = apStep(r[1], k2, x1);
    const double x2 = fmsubs(g2, d2, mul(k2, x1));
    const double d3 = apStep(r[2], k3, x2);
    const double x3 = fmsubs(g3, d3, mul(k3, x2));
    const double d4 = apStep(r[3], k4, x3);
    const double x4 = fmsubs(g4, d4, mul(k4, x3));
    const double d5 = apStep(r[4], k5, x4);
    const double comb_in = fmsubs(g5, d5, mul(k5, x4));
    double t[9];
    for (int k = 0; k < 9; ++k) t[k] = c[k].step(b, comb_in);
    const double a3 = mul(t[1], mA), a2 = mul(t[1], mB);
    const double b6 = fmsubs(t[0], mC, a3);
    const double b5 = fmadds(t[6], mD, a2);
    const double b4 = double(float(b6) + float(t[2]));
    const double b3 = fmadds(t[8], mE, b5);
    const double b2 = fnmsubs(t[3], mB, b4);
    const double b0 = fmadds(t[5], mF, b3);
    const double c12 = fmadds(t[5], mD, b2);
    const double c6 = fmadds(t[3], mA, b0);
    const double m5 = fmadds(t[7], mE, c12);
    const double m4 = fmadds(t[4], mC, c6);
    const double m3 = fmadds(t[6], mF, m5);
    const double m2 = fmadds(t[7], mG, m4);
    const double m1 = fmadds(t[8], mG, m3);
    const double c0 = fmadds(t[0], mH, m2);
    const double left = fmadds(t[4], mH, m1);
    const float leftF = float(left);
    stf(b, out0 + o, leftF);
    const double right = double(float(c0) + float(t[2]));
    stf(b, out1 + o, float(right));
    stf(b, out2 + o, float(-right));
    stf(b, out3 + o, -ldf(b, out0 + o));  // relê out0 como o original (cobre out3 == out0)
  }
  st32(b, pre.at + 16, pre.index);
  for (int k = 0; k < 5; ++k) st32(b, r[k].at + 16, r[k].index);
  for (int k = 0; k < 9; ++k) c[k].store(b);
}

#if defined(__aarch64__)
#define NIER_REVERB_FAST 1
// Mesmo reverb em blocos de 4 amostras com NEON em float (fma de um arredondamento; diferença de ULP em relação ao
// Block). Passa-tudo e matriz andam no tempo; os combs andam entre si (8 nas pistas e o nono escalar). Só vale com
// todo atraso >= 4 (ou zero), anel >= 8 e saídas iguais ou separadas; senão quem chama usa o Block.
// NIER_AUDIO_FAST=0 desliga.
namespace {
inline float32x4_t g4(const uint8_t* b, uint32_t buf, uint32_t pos, uint32_t mask) {
  if (pos + 3 <= mask) return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(b + buf + pos * 4)));
  float v[4];
  for (uint32_t i = 0; i < 4; ++i) v[i] = ldf(b, buf + ((pos + i) & mask) * 4);
  return vld1q_f32(v);
}
inline void p4(uint8_t* b, uint32_t buf, uint32_t pos, uint32_t mask, float32x4_t x) {
  if (pos + 3 <= mask) { vst1q_u8(b + buf + pos * 4, vrev32q_u8(vreinterpretq_u8_f32(x))); return; }
  float v[4]; vst1q_f32(v, x);
  for (uint32_t i = 0; i < 4; ++i) stf(b, buf + ((pos + i) & mask) * 4, v[i]);
}
inline void tr4(float32x4_t* v) {
  const float32x4_t a = vtrn1q_f32(v[0], v[1]), c = vtrn2q_f32(v[0], v[1]), d = vtrn1q_f32(v[2], v[3]), e = vtrn2q_f32(v[2], v[3]);
  v[0] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(d)));
  v[1] = vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(c), vreinterpretq_f64_f32(e)));
  v[2] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(a), vreinterpretq_f64_f32(d)));
  v[3] = vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(c), vreinterpretq_f64_f32(e)));
}
}  // namespace

bool FastOk(const uint8_t* b, uint32_t st, uint32_t out0, uint32_t out1, uint32_t out2, uint32_t out3, uint32_t count) {
  auto ok = [&](uint32_t at) {
    const uint32_t mask = ld32(b, at + 20), d = ld32(b, at + 12) & mask;
    return mask >= 7 && (d == 0 || d >= 4) && uint64_t(ld32(b, at + 4)) + 4ull * mask + 4 <= (1ull << 32);
  };
  if (!ok(st + 1828)) return false;
  for (uint32_t a : {1648u, 1684u, 1720u, 1756u, 1792u}) if (!ok(st + a)) return false;
  for (int k = 0; k < 9; ++k) if (!ok(st + 28 + 180 * k)) return false;
  const uint32_t o[4] = {out0, out1, out2, out3};
  for (int i = 0; i < 4; ++i) {
    if (uint64_t(o[i]) + 4ull * count > (1ull << 32)) return false;
    for (int j = 0; j < i; ++j) {
      const uint32_t d = o[i] > o[j] ? o[i] - o[j] : o[j] - o[i];
      if (d && d < 4ull * count) return false;
    }
  }
  return true;
}

// count é múltiplo de 4.
void BlockFast(uint8_t* b, uint32_t st, uint32_t out0, uint32_t out1, uint32_t out2, uint32_t out3, uint32_t count,
               bool constInput, double input) {
  Ring pre, r[5];
  pre.load(b, st + 1828);
  static constexpr uint32_t kAp[5] = {1648, 1684, 1720, 1756, 1792};
  float k[5], g[5];
  for (int i = 0; i < 5; ++i) { r[i].load(b, st + kAp[i]); k[i] = ldf(b, st + kAp[i] + 28); g[i] = ldf(b, st + kAp[i] + 32); }
  const float preGain = ldf(b, st + 1860) * ldf(b, kPreGain);
  Comb c[9];
  for (int i = 0; i < 9; ++i) c[i].load(b, st + 28 + 180 * i);
  const float mA = ldf(b, kMixA), mB = ldf(b, kMixB), mC = ldf(b, kMixC), mD = ldf(b, kMixD);
  const float mE = ldf(b, kMixE), mF = ldf(b, kMixF), mG = ldf(b, kMixG), mH = ldf(b, kMixH);
  struct G { float32x4_t b0, b1, b2, a1, a2, sc, lp1, lp2, ap0, ap1; } q[2];
  for (int j = 0; j < 2; ++j) {
    auto lane = [&](auto f) { const float v[4] = {float(f(c[4 * j])), float(f(c[4 * j + 1])), float(f(c[4 * j + 2])), float(f(c[4 * j + 3]))}; return vld1q_f32(v); };
    q[j] = {lane([](Comb& x) { return x.b0; }), lane([](Comb& x) { return x.b1; }), lane([](Comb& x) { return x.b2; }),
            lane([](Comb& x) { return x.a1; }), lane([](Comb& x) { return x.a2; }), lane([](Comb& x) { return x.scale; }),
            lane([](Comb& x) { return x.lp1; }), lane([](Comb& x) { return x.lp2; }), lane([](Comb& x) { return x.ap0; }),
            lane([](Comb& x) { return x.ap1; })};
  }
  const float n_b0 = c[8].b0, n_b1 = c[8].b1, n_b2 = c[8].b2, n_a1 = c[8].a1, n_a2 = c[8].a2, n_sc = c[8].scale;
  float n_lp1 = c[8].lp1, n_lp2 = c[8].lp2, n_ap0 = c[8].ap0, n_ap1 = c[8].ap1;
  const float32x4_t constIn = vdupq_n_f32(float(input));
  for (uint32_t i = 0; i < count; i += 4) {
    const uint32_t o = 4 * i;
    const float32x4_t in = constInput ? constIn : vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(b + out0 + o)));
    float32x4_t x = g4(b, pre.buf, (pre.index - pre.delay + 1) & pre.mask, pre.mask);
    p4(b, pre.buf, (pre.index + 1) & pre.mask, pre.mask, vmulq_n_f32(in, preGain));
    pre.index = (pre.index + 4) & pre.mask;
    for (int s = 0; s < 5; ++s) {
      Ring& z = r[s];
      const float32x4_t d = g4(b, z.buf, (z.index - z.delay + 1) & z.mask, z.mask);
      p4(b, z.buf, (z.index + 1) & z.mask, z.mask, vfmaq_n_f32(x, d, k[s]));
      z.index = (z.index + 4) & z.mask;
      const float32x4_t kx = vmulq_n_f32(x, k[s]);
      x = vfmaq_n_f32(vnegq_f32(kx), d, g[s]);
    }
    float32x4_t t[9];
    for (int j = 0; j < 9; ++j) t[j] = g4(b, c[j].ring, (c[j].index - c[j].delay + 1) & c[j].mask, c[j].mask);
    float xs[4]; vst1q_f32(xs, x);
    for (int j = 0; j < 2; ++j) {
      G& z = q[j];
      float32x4_t v[4] = {t[4 * j], t[4 * j + 1], t[4 * j + 2], t[4 * j + 3]};
      tr4(v);
      for (int n = 0; n < 4; ++n) {
        const float32x4_t d = v[n];
        float32x4_t acc = vfmaq_f32(vmulq_f32(z.b2, z.lp2), z.b0, d);
        acc = vfmaq_f32(acc, z.b1, z.lp1);
        acc = vfmsq_f32(acc, z.a2, z.ap1);
        acc = vfmsq_f32(acc, z.a1, z.ap0);
        z.lp2 = z.lp1; z.lp1 = d; z.ap1 = z.ap0; z.ap0 = acc;
        v[n] = vaddq_f32(vmulq_f32(z.sc, acc), vdupq_n_f32(xs[n]));
      }
      tr4(v);
      for (int n = 0; n < 4; ++n) {
        Comb& e = c[4 * j + n];
        p4(b, e.ring, (e.index + 1) & e.mask, e.mask, v[n]);
        e.index = (e.index + 4) & e.mask;
      }
    }
    {
      float d[4], w[4]; vst1q_f32(d, t[8]);
      for (int n = 0; n < 4; ++n) {
        float acc = __builtin_fmaf(n_b0, d[n], n_b2 * n_lp2);
        acc = __builtin_fmaf(n_b1, n_lp1, acc);
        acc = __builtin_fmaf(-n_a2, n_ap1, acc);
        acc = __builtin_fmaf(-n_a1, n_ap0, acc);
        n_lp2 = n_lp1; n_lp1 = d[n]; n_ap1 = n_ap0; n_ap0 = acc;
        w[n] = n_sc * acc + xs[n];
      }
      p4(b, c[8].ring, (c[8].index + 1) & c[8].mask, c[8].mask, vld1q_f32(w));
      c[8].index = (c[8].index + 4) & c[8].mask;
    }
    const float32x4_t a3 = vmulq_n_f32(t[1], mA), a2 = vmulq_n_f32(t[1], mB);
    const float32x4_t b6 = vnegq_f32(vfmsq_n_f32(a3, t[0], mC));
    const float32x4_t b5 = vfmaq_n_f32(a2, t[6], mD);
    const float32x4_t b4 = vaddq_f32(b6, t[2]);
    const float32x4_t b3 = vfmaq_n_f32(b5, t[8], mE);
    const float32x4_t b2 = vfmsq_n_f32(b4, t[3], mB);
    const float32x4_t b0 = vfmaq_n_f32(b3, t[5], mF);
    const float32x4_t c12 = vfmaq_n_f32(b2, t[5], mD);
    const float32x4_t c6 = vfmaq_n_f32(b0, t[3], mA);
    const float32x4_t m5 = vfmaq_n_f32(c12, t[7], mE);
    const float32x4_t m4 = vfmaq_n_f32(c6, t[4], mC);
    const float32x4_t m3 = vfmaq_n_f32(m5, t[6], mF);
    const float32x4_t m2 = vfmaq_n_f32(m4, t[7], mG);
    const float32x4_t m1 = vfmaq_n_f32(m3, t[8], mG);
    const float32x4_t c0 = vfmaq_n_f32(m2, t[0], mH);
    const float32x4_t left = vfmaq_n_f32(m1, t[4], mH), right = vaddq_f32(c0, t[2]);
    auto out = [&](uint32_t at, float32x4_t v) { vst1q_u8(b + at, vrev32q_u8(vreinterpretq_u8_f32(v))); };
    out(out0 + o, left); out(out1 + o, right); out(out2 + o, vnegq_f32(right));
    out(out3 + o, vnegq_f32(vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(b + out0 + o)))));
  }
  st32(b, pre.at + 16, pre.index);
  for (int i = 0; i < 5; ++i) st32(b, r[i].at + 16, r[i].index);
  for (int j = 0; j < 2; ++j) {
    float v[4];
    auto back = [&](float32x4_t x, auto f) { vst1q_f32(v, x); for (int n = 0; n < 4; ++n) f(c[4 * j + n]) = v[n]; };
    back(q[j].lp1, [](Comb& e) -> float& { return e.lp1; });
    back(q[j].lp2, [](Comb& e) -> float& { return e.lp2; });
    back(q[j].ap0, [](Comb& e) -> float& { return e.ap0; });
    back(q[j].ap1, [](Comb& e) -> float& { return e.ap1; });
  }
  c[8].lp1 = n_lp1; c[8].lp2 = n_lp2; c[8].ap0 = n_ap0; c[8].ap1 = n_ap1;
  for (int j = 0; j < 9; ++j) c[j].store(b);
}
#endif

// Escolhe o caminho: blocos de 4 no NEON quando permitido, sobra (e o resto dos casos) no Block.
void Run(uint8_t* b, uint32_t st, uint32_t out0, uint32_t out1, uint32_t out2, uint32_t out3, uint32_t count, bool constInput, double input) {
#ifdef NIER_REVERB_FAST
  static const bool fast = !std::getenv("NIER_AUDIO_FAST") || std::atoi(std::getenv("NIER_AUDIO_FAST")) != 0;
  if (fast && FastOk(b, st, out0, out1, out2, out3, count)) {
    const uint32_t n = count & ~3u;
    if (n) BlockFast(b, st, out0, out1, out2, out3, n, constInput, input);
    out0 += 4 * n; out1 += 4 * n; out2 += 4 * n; out3 += 4 * n; count -= n;
    if (!count) return;
  }
#endif
  Block(b, st, out0, out1, out2, out3, count, constInput, input);
}
}  // namespace nier::reverb

#ifndef NIER_REVERB_TEST
extern "C" void sub_824E1800(PPCContext& ctx, uint8_t* base) {
  static const bool on = !std::getenv("NIER_REVERB_BLOCK") || std::atoi(std::getenv("NIER_REVERB_BLOCK")) != 0;
  if (!on) { __imp__sub_824E1800(ctx, base); return; }
  ctx.fpscr.disableFlushMode();  // o original desliga o "flush" de denormais antes do reverb (caudas chegam a denormal)
  using nier::reverb::ld32;
  const uint32_t st = ctx.r3.u32, desc = ctx.r4.u32;
  // Início igual ao original: quadro de pilha de 160 bytes e, se houver, o objeto em [[st+8]] recebe a chamada virtual 0.
  const uint32_t sp = ctx.r1.u32, lr = uint32_t(ctx.lr);
  const uint32_t obj = ld32(base, ld32(base, st + 8));
  if (obj) {
    ctx.r1.u32 = sp - 160;
    nier::reverb::st32(base, sp - 160, sp);
    ctx.r3.u64 = obj;
    ctx.lr = 0x824E1838;
    REX_CALL_INDIRECT_FUNC(ld32(base, ld32(base, obj)));
    ctx.r1.u32 = sp;
    ctx.lr = lr;
  }
  if (ld32(base, st + 2060) == 0) return;
  const uint32_t channels = ld32(base, desc + 64);
  const uint32_t out0 = channels > 0 ? ld32(base, desc + 0) : 0, out1 = channels > 1 ? ld32(base, desc + 4) : 0;
  const uint32_t out2 = channels > 2 ? ld32(base, desc + 8) : 0;
  const uint32_t count = channels > 3 ? ld32(base, desc + 72) : 0, out3 = channels > 3 ? ld32(base, desc + 12) : 0;
  const bool constInput = base[desc + 80] == 0;
  if (count) nier::reverb::Run(base, st, out0, out1, out2, out3, count, constInput, double(nier::reverb::ldf(base, 0x820454E0)));
  for (int k = 0; k < 4; ++k) base[desc + 80 + k] = 1;
  nier::reverb::st32(base, desc + 68, 4);
  ctx.r11.s64 = 1;
  ctx.r10.s64 = 4;
}
#endif
