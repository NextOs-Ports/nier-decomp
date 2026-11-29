// Prova do reverb em blocos (port/src/audio_reverb.cpp) no PC: estado, anéis e saídas aleatórios (com denormais),
// a referência é o passo amostra a amostra copiado da reconstrução verificada (src/decomp/xdk/audio_comb.cpp,
// sub_824F5E40/sub_824F5EF0). Compara a memória tocada byte a byte e mede o tempo das duas.
// clang++ -O2 -std=c++20 -DNIER_REVERB_TEST tests/audio_reverb_block_test.cpp -o /tmp/t && /tmp/t
#define NIER_REVERB_TEST
#include "../port/src/audio_reverb.cpp"
#include <sys/mman.h>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
using namespace nier::reverb;
namespace ref {
inline double combStep(uint8_t* base, uint32_t s, double input) {
  const uint32_t index = ld32(base, s + 16), mask = ld32(base, s + 20), ring = ld32(base, s + 4);
  const uint32_t read_pos = ((index - ld32(base, s + 12)) + 1) & mask;
  const double lp_prev2 = ldf(base, s + 156), lp_prev1 = ldf(base, s + 152);
  const double lp_b0 = ldf(base, s + 116), lp_b1 = ldf(base, s + 120), lp_b2 = ldf(base, s + 124);
  const double ap_prev1 = ldf(base, s + 88), ap_prev0 = ldf(base, s + 84);
  const double ap_a2 = ldf(base, s + 56), ap_a1 = ldf(base, s + 52);
  const double gain = ldf(base, s + 40);
  const double delayed = ldf(base, ring + read_pos * 4);
  const double acc0 = rf(lp_b2 * lp_prev2);
  const double acc1 = fmadds(lp_b0, delayed, acc0);
  stf(base, s + 156, static_cast<float>(lp_prev1));
  stf(base, s + 152, static_cast<float>(delayed));
  stf(base, s + 88, static_cast<float>(ap_prev0));
  const double acc2 = fmadds(lp_b1, lp_prev1, acc1);
  const double acc3 = fnmsubs(ap_a2, ap_prev1, acc2);
  const double out = fnmsubs(ap_a1, ap_prev0, acc3);
  stf(base, s + 84, static_cast<float>(out));
  const double scaled = rf(rf(gain * ldf(base, s + 28)) * out);
  const uint32_t write_pos = (index + 1) & mask;
  st32(base, s + 16, write_pos);
  stf(base, ring + write_pos * 4, static_cast<float>(rf(scaled + input)));
  return delayed;
}
struct R { uint32_t buf, delay, index, mask; };
inline R ring(const uint8_t* base, uint32_t at) { return {ld32(base, at + 4), ld32(base, at + 12), ld32(base, at + 16), ld32(base, at + 20)}; }
void step(uint8_t* base, uint32_t st, uint32_t out0, uint32_t out1, uint32_t out2, uint32_t out3, double input) {
  const R pre = ring(base, st + 1828);
  const double pre_gain = mul(ldf(base, st + 1860), ldf(base, kPreGain));
  const uint32_t pre_w = (pre.index + 1) & pre.mask, pre_r = (pre.index - pre.delay + 1) & pre.mask;
  const double x0 = ldf(base, pre.buf + pre_r * 4);
  st32(base, st + 1844, pre_w);
  stf(base, pre.buf + pre_w * 4, static_cast<float>(mul(pre_gain, input)));
  const R r1 = ring(base, st + 1648); const double k1 = ldf(base, st + 1676);
  const uint32_t w1 = (r1.index + 1) & r1.mask, rd1 = (r1.index - r1.delay + 1) & r1.mask;
  const double d1 = ldf(base, r1.buf + rd1 * 4); st32(base, st + 1664, w1); stf(base, r1.buf + w1 * 4, static_cast<float>(fmadds(k1, d1, x0)));
  const R r2 = ring(base, st + 1684); const double g1 = ldf(base, st + 1680), k2 = ldf(base, st + 1712);
  const uint32_t w2 = (r2.index + 1) & r2.mask, rd2 = (r2.index - r2.delay + 1) & r2.mask;
  const double x1 = fmsubs(g1, d1, mul(k1, x0)); const double d2 = ldf(base, r2.buf + rd2 * 4);
  st32(base, st + 1700, w2); stf(base, r2.buf + w2 * 4, static_cast<float>(fmadds(k2, d2, x1)));
  const R r3 = ring(base, st + 1720); const double g2 = ldf(base, st + 1716), k3 = ldf(base, st + 1748);
  const double x2 = fmsubs(g2, d2, mul(k2, x1));
  const uint32_t w3 = (r3.index + 1) & r3.mask, rd3 = (r3.index - r3.delay + 1) & r3.mask;
  const double d3 = ldf(base, r3.buf + rd3 * 4); st32(base, st + 1736, w3); stf(base, r3.buf + w3 * 4, static_cast<float>(fmadds(k3, d3, x2)));
  const R r4 = ring(base, st + 1756); const double g3 = ldf(base, st + 1752), k4 = ldf(base, st + 1784);
  const uint32_t w4 = (r4.index + 1) & r4.mask, rd4 = (r4.index - r4.delay + 1) & r4.mask;
  const double x3 = fmsubs(g3, d3, mul(k3, x2)); const double d4 = ldf(base, r4.buf + rd4 * 4);
  st32(base, st + 1772, w4); stf(base, r4.buf + w4 * 4, static_cast<float>(fmadds(k4, d4, x3)));
  const R r5 = ring(base, st + 1792); const double g4 = ldf(base, st + 1788), k5 = ldf(base, st + 1820);
  const double x4 = fmsubs(g4, d4, mul(k4, x3));
  const uint32_t w5 = (r5.index + 1) & r5.mask, rd5 = (r5.index - r5.delay + 1) & r5.mask;
  const double d5 = ldf(base, r5.buf + rd5 * 4); st32(base, st + 1808, w5); stf(base, r5.buf + w5 * 4, static_cast<float>(fmadds(k5, d5, x4)));
  const double g5 = ldf(base, st + 1824); const double comb_in = fmsubs(g5, d5, mul(k5, x4));
  double tap[9]; for (int k = 0; k < 9; ++k) tap[k] = combStep(base, st + 28 + 180 * k, comb_in);
  const double t0 = tap[0], t1 = tap[1], t2 = tap[2], t3 = tap[3], t4 = tap[4], t5 = tap[5], t6 = tap[6], t7 = tap[7], t8 = tap[8];
  const double mA = ldf(base, kMixA), mB = ldf(base, kMixB), mC = ldf(base, kMixC), mD = ldf(base, kMixD);
  const double mE = ldf(base, kMixE), mF = ldf(base, kMixF), mG = ldf(base, kMixG), mH = ldf(base, kMixH);
  const double a3 = mul(t1, mA), a2 = mul(t1, mB); const double b6 = fmsubs(t0, mC, a3); const double b5 = fmadds(t6, mD, a2);
  const double b4 = rf(b6 + t2); const double b3 = fmadds(t8, mE, b5); const double b2 = fnmsubs(t3, mB, b4); const double b0 = fmadds(t5, mF, b3);
  const double c12 = fmadds(t5, mD, b2); const double c6 = fmadds(t3, mA, b0); const double m5 = fmadds(t7, mE, c12); const double m4 = fmadds(t4, mC, c6);
  const double m3 = fmadds(t6, mF, m5); const double m2 = fmadds(t7, mG, m4); const double m1 = fmadds(t8, mG, m3); const double c0 = fmadds(t0, mH, m2);
  const double left = fmadds(t4, mH, m1); stf(base, out0, static_cast<float>(left));
  const double right = rf(c0 + t2); stf(base, out1, static_cast<float>(right)); stf(base, out2, static_cast<float>(-right)); stf(base, out3, -ldf(base, out0));
}
}  // namespace ref
int main() {
  const size_t G = 1ull << 32;
  auto* A = static_cast<uint8_t*>(mmap(nullptr, G, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  auto* B = static_cast<uint8_t*>(mmap(nullptr, G, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  const uint32_t ST = 0x40000000, RINGS = 0x40100000, OUT = 0x40400000, OUTN = 4 * 1024;
  const uint32_t consts[] = {kPreGain, kMixA, kMixB, kMixC, kMixD, kMixE, kMixF, kMixG, kMixH, 0x820454E0};
  long bad = 0, cases = 0, nanCases = 0; double tRef = 0, tBlk = 0;
  for (int trial = 0; trial < 400; ++trial) {
    std::mt19937 rng(trial);
    std::uniform_real_distribution<float> u(-1, 1);
    auto rnd = [&] { float v = u(rng); if (rng() % 17 == 0) v *= 1e-39f; return v; };  // denormais de vez em quando
    // estado
    for (uint32_t i = 0; i < 2048; i += 4) stf(A, ST + i, rnd() * 0.9f);
    uint32_t ringAt = RINGS;
    auto mkRing = [&](uint32_t at, uint32_t size) {
      st32(A, at + 4, ringAt); st32(A, at + 12, 1 + rng() % (size - 1)); st32(A, at + 16, rng() % size); st32(A, at + 20, size - 1);
      for (uint32_t i = 0; i < size; ++i) stf(A, ringAt + 4 * i, rnd());
      ringAt += 4 * size + 64;
    };
    mkRing(ST + 1828, 1024);
    for (uint32_t a : {1648u, 1684u, 1720u, 1756u, 1792u}) mkRing(ST + a, 512);
    for (int k = 0; k < 9; ++k) mkRing(ST + 28 + 180 * k, 1024);
    if (trial % 7 == 0) st32(A, ST + 28 + 12, 0);  // atraso zero: lê e grava a mesma posição
    for (uint32_t c : consts) stf(A, c, rnd());
    for (uint32_t i = 0; i < 4 * OUTN; i += 4) stf(A, OUT + i, rnd());
    const uint32_t count = 1 + rng() % 600; const bool constIn = trial & 1;
    const uint32_t o0 = OUT, o1 = OUT + OUTN, o2 = OUT + 2 * OUTN, o3 = (trial % 5 == 0) ? OUT : OUT + 3 * OUTN;  // às vezes out3 == out0
    const size_t span = 0x00800000;
    std::memcpy(B + ST, A + ST, span); for (uint32_t c : consts) std::memcpy(B + c, A + c, 4);
    const double in = ldf(A, 0x820454E0);
    auto t0 = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < count; ++i) ref::step(A, ST, o0 + 4 * i, o1 + 4 * i, o2 + 4 * i, o3 + 4 * i, constIn ? in : double(ldf(A, o0 + 4 * i)));
    auto t1 = std::chrono::steady_clock::now();
    Block(B, ST, o0, o1, o2, o3, count, constIn, in);
    auto t2 = std::chrono::steady_clock::now();
    tRef += std::chrono::duration<double, std::micro>(t1 - t0).count(); tBlk += std::chrono::duration<double, std::micro>(t2 - t1).count();
    // NaN: só o sinal/carga pode diferir (mesma regra "nan=payload" do comparador; o jogo não lê esses bits)
    long nanOnly = 0; bool diff = false;
    for (size_t k = 0; k < span; k += 4) {
      const uint32_t a = ld32(A, ST + k), b = ld32(B, ST + k);
      if (a == b) continue;
      if ((a & 0x7f800000) == 0x7f800000 && (a & 0x7fffff) && (b & 0x7f800000) == 0x7f800000 && (b & 0x7fffff)) { ++nanOnly; continue; }
      diff = true; break;
    }
    nanCases += nanOnly > 0;
    ++cases; if (diff) { ++bad; if (bad < 5) { size_t k = 0; while (A[ST + k] == B[ST + k]) ++k; std::printf("DIFERENTE no caso %d (count %u) 1º byte em +0x%zx (ref %08x bloco %08x)\n", trial, count, k, ld32(A, ST + (k & ~3ul)), ld32(B, ST + (k & ~3ul))); } }
  }
  std::printf("%ld casos, %ld diferentes (%ld só com sinal de NaN diferente, aceito); tempo amostra a amostra %.0f us, em bloco %.0f us (%.2fx)\n", cases, bad, nanCases, tRef, tBlk, tRef / tBlk);
#ifdef NIER_REVERB_FAST
  // Caminho NEON: coeficientes estáveis (como os do jogo), 200 blocos de 128 amostras; erro máximo em LSB de 16 bits.
  long zeros = 0; double worst = 0, tb = 0, tf = 0; long used = 0, fcases = 0;
  for (int trial = 0; trial < 60; ++trial) {
    std::mt19937 rng(9000 + trial); std::uniform_real_distribution<float> u(-1, 1);
    for (uint32_t i = 0; i < 2048; i += 4) stf(A, ST + i, u(rng) * 0.5f);
    uint32_t at = RINGS;
    auto mk = [&](uint32_t a, uint32_t size) { st32(A, a + 4, at); st32(A, a + 12, 4 + rng() % (size - 4)); st32(A, a + 16, rng() % size); st32(A, a + 20, size - 1); for (uint32_t i = 0; i < size; ++i) stf(A, at + 4 * i, u(rng) * 0.1f); at += 4 * size + 64; };
    mk(ST + 1828, 1024); for (uint32_t a : {1648u, 1684u, 1720u, 1756u, 1792u}) { mk(ST + a, 512); const float k = 0.3f + 0.3f * std::abs(u(rng)); stf(A, ST + 0 + a + 28, k); stf(A, ST + a + 32, 1); }
    for (int k = 0; k < 9; ++k) { const uint32_t s = ST + 28 + 180 * k; mk(s, 1024); stf(A, s + 116, 0.3f); stf(A, s + 120, 0.2f); stf(A, s + 124, 0.1f); stf(A, s + 52, 0.2f * u(rng)); stf(A, s + 56, 0.1f * u(rng)); stf(A, s + 40, 0.8f); stf(A, s + 28, 0.6f); }
    if (trial % 6 == 0) { st32(A, ST + 28 + 12, 0); st32(A, ST + 1648 + 12, 0); }  // atraso zero: lê e grava a mesma posição
    if (trial % 6 == 1) st32(A, ST + 1828 + 12, 1023);
    for (uint32_t c : consts) stf(A, c, 0.3f + 0.2f * u(rng));
    std::memcpy(B + ST, A + ST, 0x00800000); for (uint32_t c : consts) std::memcpy(B + c, A + c, 4);
    for (int blk = 0; blk < 200; ++blk) {
      const uint32_t n = blk % 9 == 0 ? 126 : blk % 5 == 0 ? 1 + rng() % 600 : 128, o0 = OUT, o1 = OUT + OUTN, o2 = OUT + 2 * OUTN, o3 = trial % 5 ? OUT + 3 * OUTN : OUT;
      for (uint32_t i = 0; i < n; ++i) { const float v = 0.5f * u(rng); stf(A, o0 + 4 * i, v); stf(B, o0 + 4 * i, v); }
      ++fcases; used += FastOk(B, ST, o0, o1, o2, o3, n);
      auto t0 = std::chrono::steady_clock::now(); Block(A, ST, o0, o1, o2, o3, n, trial & 1, 0.25);
      auto t1 = std::chrono::steady_clock::now(); Run(B, ST, o0, o1, o2, o3, n, trial & 1, 0.25);
      auto t2 = std::chrono::steady_clock::now();
      tb += std::chrono::duration<double, std::micro>(t1 - t0).count(); tf += std::chrono::duration<double, std::micro>(t2 - t1).count();
      for (uint32_t o : {o0, o1, o2, o3}) for (uint32_t i = 0; i < n; ++i) { worst = std::max(worst, std::abs(double(ldf(A, o + 4 * i)) - double(ldf(B, o + 4 * i)))); if (ldf(B, o + 4 * i) == 0 && ldf(A, o + 4 * i) != 0) ++zeros; }
    }
    for (int k = 0; k < 9; ++k) if (ld32(A, ST + 44 + 180 * k) != ld32(B, ST + 44 + 180 * k)) { std::puts("índice de comb diferente"); ++bad; }
  }
  std::printf("NEON: erro máx %.5f LSB16 em %ld blocos (%ld pelo caminho rápido); bloco %.0f us, NEON %.0f us (%.2fx)\n", worst * 32768, fcases, used, tb, tf, tb / tf);
  std::printf("NEON: amostras zeradas a mais: %ld\n", zeros);
  if (!(worst * 32768 <= 1) || used != fcases || zeros) ++bad;
#endif
  return bad != 0;
}
