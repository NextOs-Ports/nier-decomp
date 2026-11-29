// Núcleos rápidos do som: mesmos filtros e misturas, em float com fma de arredondamento único (a tradução faz a conta em
// double e arredonda a float; a diferença fica em 1 ULP por operação). NIER_AUDIO_FAST=0 volta às contas da reconstrução
// verificada. No comparador (NIER_VERIFY) ficam desligados, porque ele exige igualdade de bits.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nier::audio_fast {
inline bool on() {
#ifdef NIER_VERIFY
    static const bool v = std::getenv("NIER_AUDIO_FAST") && std::atoi(std::getenv("NIER_AUDIO_FAST")) != 0;  // só no diagnóstico
    return v;
#else
    static const bool v = !std::getenv("NIER_AUDIO_FAST") || std::atoi(std::getenv("NIER_AUDIO_FAST")) != 0;
    return v;
#endif
}
inline float get(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
inline void put(uint8_t* p, float f) { uint32_t v; std::memcpy(&v, &f, 4); v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }
#if defined(__aarch64__)
inline float32x4_t get4(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
inline void put4(uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
#endif
// n é múltiplo de 8 nos três laços abaixo (o guest arredonda o bloco final para cima).
inline void mix(uint8_t* dst, const uint8_t* src, float gain, uint32_t n) {
#if defined(__aarch64__)
    for (uint32_t i = 0; i < n * 4; i += 32) {
        const float32x4_t a = get4(src + i), b = get4(src + i + 16), c = get4(dst + i), d = get4(dst + i + 16);
        put4(dst + i, vfmaq_n_f32(c, a, gain));
        put4(dst + i + 16, vfmaq_n_f32(d, b, gain));
    }
#else
    for (uint32_t i = 0; i < n * 4; i += 4) put(dst + i, std::fma(get(src + i), gain, get(dst + i)));
#endif
}
inline void add(uint8_t* dst, const uint8_t* src, uint32_t n) {
#if defined(__aarch64__)
    for (uint32_t i = 0; i < n * 4; i += 32) {
        const float32x4_t a = get4(src + i), b = get4(src + i + 16), c = get4(dst + i), d = get4(dst + i + 16);
        put4(dst + i, vaddq_f32(c, a));
        put4(dst + i + 16, vaddq_f32(d, b));
    }
#else
    for (uint32_t i = 0; i < n * 4; i += 4) put(dst + i, get(dst + i) + get(src + i));
#endif
}
// ganho(i) = i*step + from
inline void ramp(uint8_t* dst, const uint8_t* src, float step, float from, uint32_t n) {
#if defined(__aarch64__)
    static const float k03[4] = {0, 1, 2, 3};
    float32x4_t idx = vld1q_f32(k03);
    const float32x4_t four = vdupq_n_f32(4), base = vdupq_n_f32(from);
    for (uint32_t i = 0; i < n * 4; i += 16) {
        const float32x4_t g = vfmaq_n_f32(base, idx, step);
        put4(dst + i, vfmaq_f32(get4(dst + i), g, get4(src + i)));
        idx = vaddq_f32(idx, four);
    }
#else
    for (uint32_t i = 0; i < n; ++i)
        put(dst + 4 * i, std::fma(std::fma(float(i), step, from), get(src + 4 * i), get(dst + 4 * i)));
#endif
}
// 32 amostras de ADX: 16 bytes de nibbles; scaled[k] = resíduo[k] * escala. A soma começa pelo termo mais velho, então a
// dependência entre amostras é de uma fma só. Devolve as duas últimas amostras em last/older.
inline void adpcm(uint8_t* out, const uint8_t* in, const float* scaled, float a, float b, float& last, float& older) {
    float s[32], l = last, o = older;
    for (unsigned i = 0; i < 32; i += 2) {
        const uint8_t v = in[i >> 1];
        const float p = std::fma(o, b, scaled[v >> 4]);
        const float s0 = std::fma(l, a, p);
        const float q = std::fma(l, b, scaled[v & 15]);
        const float s1 = std::fma(s0, a, q);
        s[i] = s0; s[i + 1] = s1; o = s0; l = s1;
    }
#if defined(__aarch64__)
    for (unsigned i = 0; i < 32; i += 4) put4(out + 4 * i, vld1q_f32(s + i));
#else
    for (unsigned i = 0; i < 32; ++i) put(out + 4 * i, s[i]);
#endif
    last = l; older = o;
}
// Biquad em forma direta I sobre n amostras no lugar; devolve o último feed-forward.
inline float biquad(uint8_t* p, uint32_t n, float b0, float b1, float b2, float a1, float a2, float gain, float& x1r,
                    float& x2r, float& y1r, float& y2r) {
    float x1 = x1r, x2 = x2r, y1 = y1r, y2 = y2r, feed = 0;
    for (uint32_t i = 0; i < n; ++i, p += 4) {
        const float x = get(p);
        feed = std::fma(b1, x1, std::fma(b0, x, b2 * x2));
        const float y = std::fma(-a1, y1, std::fma(-a2, y2, feed));
        put(p, gain * y);
        x2 = x1; x1 = x; y2 = y1; y1 = y;
    }
    x1r = x1; x2r = x2; y1r = y1; y2r = y2;
    return feed;
}
// Interpolação linear: a fase e o consumo são os da tradução (float, subtração um a um), só a conta da amostra muda.
inline void resample(uint8_t* out, const uint8_t* src, uint32_t count, uint32_t frames, float step, float& phaseRef,
                     float& prevRef, float& nextRef, uint32_t consumed) {
    float phase = phaseRef, prev = prevRef, next = nextRef;
    for (uint32_t i = 0; i < frames; ++i, out += 4) {
        while (!(phase < 1) && consumed < count) {
            phase -= 1; ++consumed; prev = next; next = get(src); src += 4;
        }
        const float a = 1 - phase, b = next * phase;
        put(out, std::fma(a, prev, b));
        phase += step;
    }
    phaseRef = phase; prevRef = prev; nextRef = next;
}
} // namespace nier::audio_fast
