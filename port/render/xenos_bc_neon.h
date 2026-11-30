// Um bloco 4x4 DXT1/DXT3/DXT5 inteiro em NEON, direto na imagem de destino. Saída byte a byte igual à de
// DecodeColorBlock/DecodeAlpha5 (tests/bc_neon_test.cpp); ligado por NIER_TEXTURE_BLOCK_FAST (padrão).
#pragma once
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#include <cstdint>
#include <cstring>

namespace nier::xenos::bc_neon {

struct Expand565 {
  uint8_t five[32], six[64];
  constexpr Expand565() : five{}, six{} {
    for (int i = 0; i < 32; ++i) five[i] = uint8_t(i * 255 / 31);
    for (int i = 0; i < 64; ++i) six[i] = uint8_t(i * 255 / 63);
  }
};
inline constexpr Expand565 kExpand;

inline uint32_t Color565(uint32_t c) {
  return uint32_t(kExpand.five[(c >> 11) & 31]) | uint32_t(kExpand.six[(c >> 5) & 63]) << 8 |
         uint32_t(kExpand.five[c & 31]) << 16 | 0xFF000000u;
}

// Troca de bytes da fetch constant em 8 ou 16 bytes de uma vez.
inline uint8x16_t SwapBytes(uint8x16_t v, uint32_t endian) {
  switch (endian) {
    case 1: return vrev16q_u8(v);
    case 2: return vrev32q_u8(v);
    case 3: return vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(v)));
    default: return v;
  }
}

inline uint8x16_t ColorPalette(uint32_t ends, bool dxt1) {
  const uint32_t c0 = ends & 0xFFFF, c1 = ends >> 16;
  const uint8x8_t pair = vcreate_u8(uint64_t(Color565(c0)) | uint64_t(Color565(c1)) << 32);  // c0, c1
  const uint8x8_t flip = vreinterpret_u8_u32(vrev64_u32(vreinterpret_u32_u8(pair)));          // c1, c0
  if (!dxt1 || c0 > c1) {
    const uint16x8_t sum = vaddw_u8(vshll_n_u8(pair, 1), flip);  // 2a+b, a+2b
    const uint16x8_t third = vcombine_u16(vshrn_n_u32(vmull_n_u16(vget_low_u16(sum), 21846), 16),
                                          vshrn_n_u32(vmull_n_u16(vget_high_u16(sum), 21846), 16));
    return vcombine_u8(pair, vmovn_u16(third));  // alfa: 3 * 255 / 3 = 255
  }
  const uint8x8_t half = vhadd_u8(pair, flip);  // cópia nas duas metades; a 4ª cor é zero
  return vcombine_u8(pair, vreinterpret_u8_u32(vset_lane_u32(0, vreinterpret_u32_u8(half), 1)));
}

// 16 índices de 2 bits -> 4 linhas de 4 cores.
inline void Expand(uint8x16_t palette, uint32_t bits, uint8x16_t rows[4]) {
  const uint32x4_t words = vshlq_u32(vdupq_n_u32(bits), int32x4_t{0, -8, -16, -24});
  const uint8x16_t rowBits = vqtbl1q_u8(vreinterpretq_u8_u32(words), uint8x16_t{0,0,0,0, 4,4,4,4, 8,8,8,8, 12,12,12,12});
  const uint8x16_t index = vandq_u8(vshlq_u8(rowBits, int8x16_t{0,-2,-4,-6, 0,-2,-4,-6, 0,-2,-4,-6, 0,-2,-4,-6}), vdupq_n_u8(3));
  const uint8x16_t base = vshlq_n_u8(index, 2), step = uint8x16_t{0,1,2,3, 0,1,2,3, 0,1,2,3, 0,1,2,3};
  const uint8x16_t lo = vzip1q_u8(base, base), hi = vzip2q_u8(base, base);
  rows[0] = vqtbl1q_u8(palette, vaddq_u8(vzip1q_u8(lo, lo), step));
  rows[1] = vqtbl1q_u8(palette, vaddq_u8(vzip2q_u8(lo, lo), step));
  rows[2] = vqtbl1q_u8(palette, vaddq_u8(vzip1q_u8(hi, hi), step));
  rows[3] = vqtbl1q_u8(palette, vaddq_u8(vzip2q_u8(hi, hi), step));
}

inline uint8x16_t Alpha5(uint64_t word) {
  const uint32_t a0 = word & 255, a1 = (word >> 8) & 255;
  uint8x8_t table;
  if (a0 > a1) {
    const uint16x8_t sum = vmlaq_n_u16(vmulq_n_u16(uint16x8_t{7,0,6,5,4,3,2,1}, uint16_t(a0)), uint16x8_t{0,7,1,2,3,4,5,6}, uint16_t(a1));
    table = vmovn_u16(vcombine_u16(vshrn_n_u32(vmull_n_u16(vget_low_u16(sum), 9363), 16), vshrn_n_u32(vmull_n_u16(vget_high_u16(sum), 9363), 16)));
  } else {
    const uint16x8_t sum = vmlaq_n_u16(vmulq_n_u16(uint16x8_t{5,0,4,3,2,1,0,0}, uint16_t(a0)), uint16x8_t{0,5,1,2,3,4,0,0}, uint16_t(a1));
    table = vmovn_u16(vcombine_u16(vshrn_n_u32(vmull_n_u16(vget_low_u16(sum), 13108), 16), vshrn_n_u32(vmull_n_u16(vget_high_u16(sum), 13108), 16)));
    table = vset_lane_u8(255, table, 7);
  }
  const uint64_t bits = word >> 16;
  const uint32x4_t lo = vdupq_n_u32(uint32_t(bits) & 0xFFFFFF), hi = vdupq_n_u32(uint32_t(bits >> 24) & 0xFFFFFF);
  const int32x4_t first{0, -3, -6, -9}, second{-12, -15, -18, -21};
  const uint16x8_t a = vcombine_u16(vmovn_u32(vshlq_u32(lo, first)), vmovn_u32(vshlq_u32(lo, second)));
  const uint16x8_t b = vcombine_u16(vmovn_u32(vshlq_u32(hi, first)), vmovn_u32(vshlq_u32(hi, second)));
  const uint8x16_t index = vandq_u8(vcombine_u8(vmovn_u16(a), vmovn_u16(b)), vdupq_n_u8(7));
  return vqtbl1q_u8(vcombine_u8(table, table), index);
}
inline uint8x16_t Alpha3(uint64_t word) {
  const uint8x8_t v = vcreate_u8(word);
  const uint8x8_t lo = vand_u8(v, vdup_n_u8(15)), hi = vshr_n_u8(v, 4);
  return vmulq_u8(vcombine_u8(vzip1_u8(lo, hi), vzip2_u8(lo, hi)), vdupq_n_u8(17));
}

// Formato: 1, 3 ou 5. Lê 8 ou 16 bytes de `src`, escreve 4 linhas de 16 bytes a `stride` de distância.
template<int Format>
inline void Block(const uint8_t* src, uint32_t endian, uint8_t* dst, size_t stride) {
  uint8x16_t raw = Format == 1 ? vcombine_u8(vld1_u8(src), vdup_n_u8(0)) : vld1q_u8(src);
  raw = SwapBytes(raw, endian);
  const uint64_t color = vgetq_lane_u64(vreinterpretq_u64_u8(raw), Format == 1 ? 0 : 1);
  uint8x16_t rows[4];
  Expand(ColorPalette(uint32_t(color), Format == 1), uint32_t(color >> 32), rows);
  if constexpr (Format != 1) {
    const uint64_t word = vgetq_lane_u64(vreinterpretq_u64_u8(raw), 0);
    const uint8x16_t alpha = Format == 5 ? Alpha5(word) : Alpha3(word);
    const uint8x16_t rgb = vreinterpretq_u8_u32(vdupq_n_u32(0x00FFFFFF));
    const uint8x16_t place{255,255,255,0, 255,255,255,1, 255,255,255,2, 255,255,255,3};
    for (int r = 0; r < 4; ++r)
      rows[r] = vorrq_u8(vandq_u8(rows[r], rgb), vqtbl1q_u8(alpha, vorrq_u8(place, vreinterpretq_u8_u32(vdupq_n_u32(uint32_t(r * 4) << 24)))));
  }
  for (int r = 0; r < 4; ++r) vst1q_u8(dst + size_t(r) * stride, rows[r]);
}

}  // namespace nier::xenos::bc_neon
#endif
