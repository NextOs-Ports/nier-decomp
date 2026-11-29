// Carga e gravação VMX sem tabela: no SDK a máscara de inversão de bytes (VectorMaskL) é um array mutável, então toda
// lvx/stvx traduzida lê a máscara da memória, faz AND 0x8F e TBL. Aqui ela é constante e a inversão completa vira
// REV64 + EXT (mesmos bits). Incluído à força em nier_recomp e nier_decomp no ARM64; NIER_VMX_SWAP=OFF no CMake desliga.
#pragma once
#if defined(__cplusplus) && defined(__aarch64__)
#include <rex/ppc/intrinsics.h>
#include <arm_neon.h>
namespace nier::vmx {
struct alignas(16) Table { unsigned char v[256]; };
constexpr Table Left() {
  Table t{};
  for (int n = 0; n < 16; ++n)
    for (int i = 0; i < 16; ++i) t.v[n * 16 + i] = i < n ? 0xFF : static_cast<unsigned char>(15 - (i - n));
  return t;
}
inline constexpr Table kLeft = Left();
__attribute__((always_inline)) inline simde__m128i Shuffle(simde__m128i a, simde__m128i b) {
  const uint8x16_t m = simde__m128i_to_neon_u8(b), x = simde__m128i_to_neon_u8(a);
  const uint64x2_t q = vreinterpretq_u64_u8(m);
  const uint64_t lo = vgetq_lane_u64(q, 0), hi = vgetq_lane_u64(q, 1);
  if (__builtin_constant_p(lo == 0x08090A0B0C0D0E0Full && hi == 0x0001020304050607ull)) {
    if (lo == 0x08090A0B0C0D0E0Full && hi == 0x0001020304050607ull) {
      const uint8x16_t r = vrev64q_u8(x);
      return simde__m128i_from_neon_u8(vextq_u8(r, r, 8));
    }
    if (lo == 0x0405060700010203ull && hi == 0x0C0D0E0F08090A0Bull) return simde__m128i_from_neon_u8(vrev32q_u8(x));
  }
  return simde__m128i_from_neon_u8(vqtbl1q_u8(x, vandq_u8(m, vdupq_n_u8(0x8F))));
}
}  // namespace nier::vmx
#define VectorMaskL (::nier::vmx::kLeft.v)
#define simde_mm_shuffle_epi8(a, b) ::nier::vmx::Shuffle((a), (b))
#endif
