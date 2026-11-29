// Four-lane sine/cosine approximation used by the game's VMX math code.
// Retain the two-step quadrant reduction and polynomial coefficients from the guest.
#include "particle_math.h"
using namespace nier::particle;

namespace {
Vector madd(Vector a, Vector b, Vector c) {
    return simde_mm_add_ps(simde_mm_mul_ps(a, b), c);
}
Vector nmsub(Vector a, Vector b, Vector c) {
    return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a, b), c), simde_mm_set1_ps(-0.f));
}
template<int Lane> Vector splat(Vector v) {
    return simde_mm_shuffle_ps(v, v, (3 - Lane) * 0x55);
}
}
NIER_DECOMP(sub_82100CE8) {
    const Vector angles = load(base, ctx.r3.u32);
    const Vector reduction = load(base, 0x82000790);
    const Vector high = load(base, 0x820A7170), low = load(base, 0x820A7160);
    const Vector zero = simde_mm_setzero_ps(), sign = simde_mm_set1_ps(-0.f);
    ctx.fpscr.enableFlushMode();
    const Vector scaled = simde_mm_mul_ps(angles, splat<0>(reduction));
    const Vector half = simde_mm_or_ps(simde_mm_set1_ps(0.5f), simde_mm_and_ps(sign, scaled));
    const auto quadrant = rex::ppc::simde_mm_vctsxs(simde_mm_add_ps(scaled, half));
    const Vector q = simde_mm_cvtepi32_ps(quadrant);
    const Vector x = nmsub(q, splat<2>(reduction), nmsub(q, splat<1>(reduction), angles));
    const Vector x2 = madd(x, x, zero);
    const Vector even = madd(madd(madd(splat<0>(high), x2, splat<1>(high)), x2, splat<0>(low)),
                             x2, simde_mm_set1_ps(1.f));
    const Vector odd = madd(madd(madd(splat<2>(high), x2, splat<3>(high)), x2, splat<1>(low)),
                            madd(x2, x, zero), x);
    const auto oddQuadrant = simde_mm_castsi128_ps(simde_mm_slli_epi32(quadrant, 31));
    const auto sineSign = simde_mm_castsi128_ps(simde_mm_slli_epi32(simde_mm_and_si128(quadrant, simde_mm_set1_epi32(2)), 30));
    const auto next = simde_mm_add_epi32(quadrant, simde_mm_set1_epi32(1));
    const auto cosineSign = simde_mm_castsi128_ps(simde_mm_slli_epi32(simde_mm_and_si128(next, simde_mm_set1_epi32(2)), 30));
    store(base, ctx.r4.u32, simde_mm_xor_ps(simde_mm_blendv_ps(odd, even, oddQuadrant), sineSign));
    store(base, ctx.r5.u32, simde_mm_xor_ps(simde_mm_blendv_ps(even, odd, oddQuadrant), cosineSign));
}
NIER_VERIFY_SPEC(sub_82100CE8, 0x82100CE8, "r3=bptr r4=bptr r5=bptr fixture=angle_lanes nan=payload");
