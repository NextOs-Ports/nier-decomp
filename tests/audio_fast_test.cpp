// Prova dos núcleos de src/decomp/xdk/audio_fast.h contra a conta da reconstrução verificada (double arredondado a
// float): erro máximo em LSB de 16 bits (1/32768) e tempo das duas. Rodar no ARM64 (qemu-aarch64 para o erro, A35 para o tempo).
#include "../src/decomp/xdk/audio_fast.h"
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>
#include <algorithm>
using namespace nier::audio_fast;
static std::mt19937 rng(7);
static float rnd(float m) { return std::uniform_real_distribution<float>(-m, m)(rng); }
template <class F> double ns(F f, int n) { auto t = std::chrono::steady_clock::now(); for (int i = 0; i < n; ++i) f(); return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() / n; }
static const bool timing = std::getenv("TEMPO") != nullptr;
static int fail = 0;
static void rep(const char* n, double err, double ref, double fast) {
    printf("%-9s erro máx %.4f LSB16  %s", n, err * 32768, err * 32768 <= 1 ? "ok" : "FALHOU");
    if (err * 32768 > 1) fail = 1;
    if (timing) printf("  ref %.0f ns  novo %.0f ns  %.2fx", ref, fast, ref / fast);
    puts("");
}
__attribute__((noinline)) static void adpcmRef(uint8_t* out, const uint8_t* in, const float* res, float scale, float a, float b, float& last, float& older) {
    constexpr uint32_t newerLast = (1u << 0) | (1u << 2) | (1u << 14) | (1u << 16) | (1u << 21) | (1u << 28);
    auto acc = [](float x, float y, float z) { return float(double(x) * double(y) + double(z)); };
    for (unsigned w = 0; w < 4; ++w) {
        uint32_t packed; std::memcpy(&packed, in + 4 * w, 4); packed = __builtin_bswap32(packed);
        for (unsigned k = 0; k < 8; ++k, packed <<= 4) {
            const unsigned i = w * 8 + k; const bool rev = (newerLast >> i) & 1;
            const float inner = rev ? older * b : last * a, partial = acc(res[packed >> 28], scale, inner);
            const float s = rev ? acc(last, a, partial) : acc(older, b, partial);
            put(out + 4 * i, s); older = last; last = s;
        }
    }
}
__attribute__((noinline)) static void mixRef(uint8_t* d, const uint8_t* s, double g, uint32_t n) {
#if defined(__aarch64__)
    const float64x2_t gain = vdupq_n_f64(g);
    for (uint32_t i = 0; i < n * 4; i += 16) {
        const float32x4_t in = get4(s + i), old = get4(d + i);
        const float64x2_t lo = vfmaq_f64(vcvt_f64_f32(vget_low_f32(old)), vcvt_f64_f32(vget_low_f32(in)), gain);
        const float64x2_t hi = vfmaq_f64(vcvt_high_f64_f32(old), vcvt_high_f64_f32(in), gain);
        put4(d + i, vcvt_high_f32_f64(vcvt_f32_f64(lo), hi));
    }
#else
    for (uint32_t i = 0; i < n * 4; i += 4) put(d + i, float(std::fma(double(get(s + i)), g, double(get(d + i)))));
#endif
}
__attribute__((noinline)) static void rampRef(uint8_t* d, const uint8_t* s, double step, double from, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) { const float g = float(std::fma(double(float(i)), step, from)); put(d + 4 * i, float(std::fma(double(g), double(get(s + 4 * i)), double(get(d + 4 * i))))); }
}
__attribute__((noinline)) static void addRef(uint8_t* d, const uint8_t* s, uint32_t n) { for (uint32_t i = 0; i < n; ++i) put(d + 4 * i, float(double(get(d + 4 * i)) + double(get(s + 4 * i)))); }
__attribute__((noinline)) static void biquadRef(uint8_t* p, uint32_t n, float b0, float b1, float b2, float a1, float a2, float gain, float& x1, float& x2, float& y1, float& y2) {
    auto ma = [](float a, float b, float c) { return float(double(a) * double(b) + c); };
    auto sp = [](float a, float b, float c) { return float(-(double(a) * double(b) - c)); };
    for (uint32_t i = 0; i < n; ++i) { const float x = get(p + 4 * i); const float f = ma(b1, x1, ma(b0, x, b2 * x2)); const float y = sp(a1, y1, sp(a2, y2, f)); put(p + 4 * i, gain * y); x2 = x1; x1 = x; y2 = y1; y1 = y; }
}
__attribute__((noinline)) static void resRef(uint8_t* out, const uint8_t* src, uint32_t count, uint32_t frames, float step, float& phase, float& prev, float& next, uint32_t consumed) {
    for (uint32_t i = 0; i < frames; ++i) {
        while (!(phase < 1) && consumed < count) { phase -= 1; ++consumed; prev = next; next = get(src); src += 4; }
        const float a = 1 - phase, b = next * phase; put(out + i * 4, float(double(a) * prev + double(b))); phase += step;
    }
}
static double diff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t n) { double e = 0; for (uint32_t i = 0; i < n; ++i) e = std::max(e, double(std::fabs(get(&a[4 * i]) - get(&b[4 * i])))); return e; }
int main() {
    float res[16]; for (int i = 0; i < 16; ++i) res[i] = float(i < 8 ? i : i - 16);
    double err = 0, tr = 0, tf = 0;
    std::vector<uint8_t> A(8192), B(8192), S(8192);
    { // ADX real: coeficientes do filtro de 500 Hz a 48 kHz (a=1,8 b=-0,87); saída limitada
        const float a = 7334 / 4096.f, b = -3349 / 4096.f; float l0 = 0, o0 = 0, l1 = 0, o1 = 0; uint8_t in[16];
        for (int it = 0; it < 20000; ++it) {
            for (auto& x : in) x = uint8_t(rng()); const float scale = float((rng() & 0x7f) + 1) / 32768.f; float sc[16];
            for (int k = 0; k < 16; ++k) sc[k] = res[k] * scale;
            adpcmRef(A.data(), in, res, scale, a, b, l0, o0); adpcm(B.data(), in, sc, a, b, l1, o1);
            err = std::max(err, diff(A, B, 32));
        }
        if (timing) { tr = ns([&] { adpcmRef(A.data(), in, res, 0.01f, a, b, l0, o0); }, 100000); tf = ns([&] { float sc[16]; for (int k = 0; k < 16; ++k) sc[k] = res[k] * 0.01f; adpcm(B.data(), in, sc, a, b, l1, o1); asm volatile("" : : "r"(B.data()) : "memory"); }, 100000); }
        rep("adpcm", err, tr, tf);
    }
    for (uint32_t i = 0; i < 2048; ++i) put(&S[4 * i], rnd(1));
    auto fill = [&] { for (uint32_t i = 0; i < 1024; ++i) { const float v = rnd(1); put(&A[4 * i], v); put(&B[4 * i], v); } };
    err = 0; for (int i = 0; i < 2000; ++i) { fill(); const float g = rnd(1); mixRef(A.data(), S.data(), g, 128); mix(B.data(), S.data(), g, 128); err = std::max(err, diff(A, B, 128)); }
    if (timing) { tr = ns([&] { mixRef(A.data(), S.data(), 1e-3, 128); }, 100000); tf = ns([&] { mix(B.data(), S.data(), 1e-3f, 128); asm volatile("" : : "r"(B.data()) : "memory"); }, 100000); } rep("mix", err, tr, tf);
    err = 0; for (int i = 0; i < 2000; ++i) { fill(); const float s = rnd(0.01f), f = rnd(1); rampRef(A.data(), S.data(), s, f, 128); ramp(B.data(), S.data(), s, f, 128); err = std::max(err, diff(A, B, 128)); }
    if (timing) { tr = ns([&] { rampRef(A.data(), S.data(), 1e-5, 1e-3, 128); }, 50000); tf = ns([&] { ramp(B.data(), S.data(), 1e-5f, 1e-3f, 128); asm volatile("" : : "r"(B.data()) : "memory"); }, 50000); } rep("ramp", err, tr, tf);
    err = 0; for (int i = 0; i < 2000; ++i) { fill(); addRef(A.data(), S.data(), 128); add(B.data(), S.data(), 128); err = std::max(err, diff(A, B, 128)); }
    if (timing) { tr = ns([&] { addRef(A.data(), S.data(), 128); }, 50000); tf = ns([&] { add(B.data(), S.data(), 128); asm volatile("" : : "r"(B.data()) : "memory"); }, 50000); } rep("soma", err, tr, tf);
    { float a1 = -1.6f, a2 = 0.7f, b0 = 0.02f, b1 = 0.04f, b2 = 0.02f; float x[4] = {}, y[4] = {}; err = 0;
      for (int i = 0; i < 2000; ++i) { fill(); biquadRef(A.data(), 128, b0, b1, b2, a1, a2, 0.9f, x[0], x[1], x[2], x[3]); biquad(B.data(), 128, b0, b1, b2, a1, a2, 0.9f, y[0], y[1], y[2], y[3]); err = std::max(err, diff(A, B, 128)); }
      if (timing) { tr = ns([&] { biquadRef(A.data(), 128, b0, b1, b2, a1, a2, 0.9f, x[0], x[1], x[2], x[3]); }, 50000); tf = ns([&] { biquad(B.data(), 128, b0, b1, b2, a1, a2, 0.9f, y[0], y[1], y[2], y[3]); asm volatile("" : : "r"(B.data()) : "memory"); }, 50000); } rep("biquad", err, tr, tf); }
    { err = 0; for (int i = 0; i < 2000; ++i) { float st = std::uniform_real_distribution<float>(0.1f, 2.f)(rng), p0 = 0.3f, p1 = 0.3f, a0 = 0.1f, a1 = 0.1f, n0 = 0.2f, n1 = 0.2f;
        resRef(A.data(), S.data(), 300, 128, st, p0, a0, n0, 0); resample(B.data(), S.data(), 300, 128, st, p1, a1, n1, 0);
        err = std::max(err, diff(A, B, 128)); if (p0 != p1 || a0 != a1 || n0 != n1) { puts("resample: estado diferente"); fail = 1; } }
      if (timing) { float p = 0, a = 0, n = 0; tr = ns([&] { p = 0; resRef(A.data(), S.data(), 300, 128, 0.91875f, p, a, n, 0); }, 50000); tf = ns([&] { p = 0; resample(B.data(), S.data(), 300, 128, 0.91875f, p, a, n, 0); asm volatile("" : : "r"(B.data()) : "memory"); }, 50000); } rep("resample", err, tr, tf); }
    // Bordas: toda contagem múltipla de 8 até 512, origem/destino desalinhados, guarda depois do fim e nada zerado.
    long bordas = 0, ruins = 0;
    for (uint32_t n = 0; n <= 512; n += 8) for (uint32_t off = 0; off < 16; ++off) for (int op = 0; op < 3; ++op) {
        std::vector<uint8_t> X(512 * 4 + 64), Y, Z(512 * 4 + 64); for (auto& b : X) b = 0; for (uint32_t i = 0; i < 512 + 8; ++i) { put(&X[off + 4 * i], 0.25f + rnd(0.2f)); put(&Z[(16 - off) % 16 + 4 * i], 0.25f + rnd(0.2f)); }
        Y = X; const uint8_t* src = &Z[(16 - off) % 16];
        if (op == 0) { mixRef(&X[off], src, 0.5, n); mix(&Y[off], src, 0.5f, n); } else if (op == 1) { addRef(&X[off], src, n); add(&Y[off], src, n); }
        else { rampRef(&X[off], src, 1e-3, 0.25, n); ramp(&Y[off], src, 1e-3f, 0.25f, n); }
        ++bordas; bool ok = true; for (uint32_t i = 0; i < 520; ++i) { const float v = get(&Y[off + 4 * i]); ok &= std::fabs(get(&X[off + 4 * i]) - v) <= 1.f / 65536 && v != 0; }
        ruins += !ok;
    }
    printf("bordas (mistura, soma, rampa): %ld casos, %ld ruins\n", bordas, ruins);
    return fail || ruins;
}
