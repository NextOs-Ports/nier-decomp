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
  if (count) nier::reverb::Block(base, st, out0, out1, out2, out3, count, constInput, double(nier::reverb::ldf(base, 0x820454E0)));
  for (int k = 0; k < 4; ++k) base[desc + 80 + k] = 1;
  nier::reverb::st32(base, desc + 68, 4);
  ctx.r11.s64 = 1;
  ctx.r10.s64 = 4;
}
#endif
