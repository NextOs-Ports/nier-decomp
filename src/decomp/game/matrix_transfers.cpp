// VMX matrix transfers round each address down to 16 bytes. Preserve the
// four individual reads and writes when source and destination overlap.
#include "particle_math.h"
using namespace nier::guest;

static void copyMatrix(uint8_t* base, uint32_t destination, uint32_t source) {
    destination &= ~15u;
    source &= ~15u;
    for (unsigned row = 0; row < 4; ++row)
        std::memmove(base + (destination + row * 16), base + (source + row * 16), 16);
}

// stfs writes the floating-point arguments into the caller's home area. These
// bytes remain observable after the vector has been packed for the device.
static void packVector(PPCContext& ctx, uint8_t* base, uint32_t destination,
                       uint32_t firstSlot, bool hasW, uint32_t constantAddress) {
    ctx.fpscr.disableFlushMode();
    const uint32_t slots = ctx.r1.u32 + firstSlot;
    stf(base, slots, float(ctx.f1.f64));
    stf(base, slots + 8, float(ctx.f2.f64));
    stf(base, slots + 16, float(ctx.f3.f64));
    if (hasW) stf(base, slots + 24, float(ctx.f4.f64));
    const uint32_t words[] = {ld32(base, slots), ld32(base, slots + 8),
                              ld32(base, slots + 16), ld32(base, hasW ? slots + 24 : constantAddress)};
    for (unsigned lane = 0; lane < 4; ++lane)
        st32(base, (destination & ~15u) + 4 * lane, words[lane]);
}

NIER_DECOMP(sub_825AA548) {
    copyMatrix(base, ctx.r3.u32 + 464, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_825AA548, 0x825AA548, "r3=bptr r4=bptr fixture=matrix_rows offset=const:464");

NIER_DECOMP(sub_825AA4B8) {
    copyMatrix(base, ctx.r3.u32 + 400, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_825AA4B8, 0x825AA4B8, "r3=bptr r4=bptr fixture=matrix_rows offset=const:400");

NIER_DECOMP(sub_825AA580) {
    copyMatrix(base, ctx.r3.u32 + 528, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_825AA580, 0x825AA580, "r3=bptr r4=bptr fixture=matrix_rows offset=const:528");

NIER_DECOMP(sub_825997D0) {
    copyMatrix(base, ctx.r3.u32 + 1120, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_825997D0, 0x825997D0, "r3=bptr r4=bptr fixture=matrix_rows offset=const:1120");

NIER_DECOMP(sub_82599808) {
    copyMatrix(base, ctx.r3.u32 + 1184, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_82599808, 0x82599808, "r3=bptr r4=bptr fixture=matrix_rows offset=const:1184");

NIER_DECOMP(sub_822049B8) {
    copyMatrix(base, ctx.r3.u32, ctx.r4.u32 + 3392);
}
NIER_VERIFY_SPEC(sub_822049B8, 0x822049B8, "r3=bptr r4=bptr fixture=matrix_rows offset=const:-3392");

NIER_DECOMP(sub_821B61C0) {
    copyMatrix(base, ctx.r3.u32, ctx.r4.u32 + 6080);
}
NIER_VERIFY_SPEC(sub_821B61C0, 0x821B61C0, "r3=bptr r4=bptr fixture=matrix_rows offset=const:-6080");

NIER_DECOMP(sub_82218298) {
    copyMatrix(base, ctx.r3.u32, ctx.r4.u32 + 4768);
}
NIER_VERIFY_SPEC(sub_82218298, 0x82218298, "r3=bptr r4=bptr fixture=matrix_rows offset=const:-4768");

NIER_DECOMP(sub_8231A380) {
    copyMatrix(base, ctx.r3.u32, ctx.r4.u32 + 96);
}
NIER_VERIFY_SPEC(sub_8231A380, 0x8231A380, "r3=bptr r4=bptr fixture=matrix_rows offset=const:-96");

NIER_DECOMP(sub_821A6190) {
    copyMatrix(base, ctx.r3.u32, ctx.r4.u32 + 224);
}
NIER_VERIFY_SPEC(sub_821A6190, 0x821A6190, "r3=bptr r4=bptr fixture=matrix_rows offset=const:-224");

NIER_DECOMP(sub_825AA5B8) {
    packVector(ctx, base, ctx.r3.u32 + (ctx.r4.u32 + 7) * 16, 36, true, 0);
}
NIER_VERIFY_SPEC(sub_825AA5B8, 0x825AA5B8, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32 r4=range:0..32");

NIER_DECOMP(sub_82599840) {
    packVector(ctx, base, ctx.r3.u32 + (ctx.r4.u32 + 8) * 16, 36, true, 0);
}
NIER_VERIFY_SPEC(sub_82599840, 0x82599840, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32 r4=range:0..32");

NIER_DECOMP(sub_8258DBE0) {
    packVector(ctx, base, ctx.r3.u32 + 64, 28, false, 0x820454E0);
}
NIER_VERIFY_SPEC(sub_8258DBE0, 0x8258DBE0, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32");

NIER_DECOMP(sub_825999F0) {
    packVector(ctx, base, ctx.r3.u32 + 640, 28, false, 0x820007A4);
}
NIER_VERIFY_SPEC(sub_825999F0, 0x825999F0, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32");

NIER_DECOMP(sub_82599AA8) {
    packVector(ctx, base, ctx.r3.u32 + 608, 28, false, 0x820007A4);
}
NIER_VERIFY_SPEC(sub_82599AA8, 0x82599AA8, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32");

NIER_DECOMP(sub_825A2890) {
    packVector(ctx, base, ctx.r3.u32 + 8432, 28, false, 0x820454E0);
}
NIER_VERIFY_SPEC(sub_825A2890, 0x825A2890, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32");

NIER_DECOMP(sub_821014E0) {
    packVector(ctx, base, ctx.r3.u32, 28, true, 0);
}
NIER_VERIFY_SPEC(sub_821014E0, 0x821014E0, "r3=bptr f1=f32 f2=f32 f3=f32 f4=f32");

// Refine the reciprocal square root with the VMX sequence, retaining its
// rounding at each step for both length and direction.
static nier::particle::Vector refineInverseLength(nier::particle::Vector square) {
    const auto half = simde_mm_set1_ps(0.5f);
    const auto estimate = simde_mm_div_ps(simde_mm_set1_ps(1.f), simde_mm_sqrt_ps(square));
    const auto error = simde_mm_sub_ps(half, simde_mm_mul_ps(simde_mm_mul_ps(square, half),
                                                            simde_mm_mul_ps(estimate, estimate)));
    return simde_mm_add_ps(estimate, simde_mm_mul_ps(estimate, error));
}

NIER_DECOMP(sub_8210AA88) {
    using namespace nier::particle;
    const Vector input = load(base, ctx.r3.u32);
    ctx.fpscr.enableFlushMode();
    const Vector square = simde_mm_dp_ps(input, input, 0xEF);
    const Vector zero = simde_mm_setzero_ps();
    const Vector inverse = refineInverseLength(square);
    const Vector nonzero = simde_mm_cmpneq_ps(square, zero);
    const volatile float length = simde_mm_cvtss_f32(simde_mm_and_ps(nonzero, simde_mm_mul_ps(square, inverse)));
    ctx.fpscr.disableFlushMode();
    ctx.f1.f64 = length;
    if (length > ldf(base, 0x820454E0)) {
        ctx.fpscr.enableFlushMode();
        const Vector scaled = simde_mm_mul_ps(input, simde_mm_and_ps(nonzero, inverse));
        store(base, ctx.r3.u32, simde_mm_blend_ps(scaled, input, 1));
    }
}
NIER_VERIFY_SPEC(sub_8210AA88, 0x8210AA88, "r3=bptr fixture=vector_lengths nan=payload");

NIER_DECOMP(sub_8219C748) {
    using namespace nier::particle;
    const Vector origin = load(base, ctx.r4.u32);
    ctx.fpscr.enableFlushMode();
    Vector direction = simde_mm_sub_ps(load(base, ctx.r5.u32), origin);
    const Vector squared = simde_mm_dp_ps(direction, direction, 0xEF);
    const Vector one = simde_mm_set1_ps(1.f);
    const Vector corrected = refineInverseLength(squared);
    const Vector length = simde_mm_andnot_ps(simde_mm_cmpeq_ps(squared, simde_mm_setzero_ps()),
                                             simde_mm_mul_ps(squared, corrected));
    if (simde_mm_cvtss_f32(length) > 0.f) {
        Vector inv = simde_mm_div_ps(one, length);
        for (int step = 0; step < 2; ++step) {
            const Vector residual = simde_mm_sub_ps(one, simde_mm_mul_ps(length, inv));
            inv = simde_mm_add_ps(inv, simde_mm_mul_ps(residual, inv));
        }
        direction = zero_w(simde_mm_mul_ps(direction, inv));
    }
    store(base, ctx.r3.u32, simde_mm_blend_ps(origin, length, 1));
    store(base, ctx.r3.u32 + 16, direction);
}
NIER_VERIFY_SPEC(sub_8219C748, 0x8219C748, "r3=bptr r4=bptr r5=bptr fixture=vector_lengths nan=payload");
