#include "particle_math.h"

using namespace nier::guest;

NIER_DECOMP(sub_821B5678) {
    using namespace nier::particle;
    const uint32_t object = ctx.r3.u32;
    ctx.fpscr.disableFlushMode();
    const double radius = float(ldf(base, object + 2016) + ctx.f1.f64);
    // Materialize both results under their respective scalar and VMX flush modes.
    const volatile float radiusSquared = float(radius * radius);
    const Vector offset = load(base, object + 384);
    ctx.fpscr.enableFlushMode();
    Vector rotated = simde_mm_mul_ps(load(base, object + 96), simde_mm_shuffle_ps(offset, offset, 255));
    rotated = simde_mm_add_ps(simde_mm_mul_ps(load(base, object + 112), simde_mm_shuffle_ps(offset, offset, 170)), rotated);
    rotated = simde_mm_add_ps(simde_mm_mul_ps(load(base, object + 128), simde_mm_shuffle_ps(offset, offset, 85)), rotated);
    const Vector center = simde_mm_add_ps(load(base, object + 144), zero_w(rotated));
    const Vector delta = simde_mm_sub_ps(center, load(base, ctx.r4.u32));
    const volatile float distanceSquared = simde_mm_cvtss_f32(simde_mm_dp_ps(delta, delta, 0xEF));
    ctx.fpscr.disableFlushMode();
    // PowerPC ble also takes the branch for an unordered comparison.
    ctx.r3.u64 = !(distanceSquared > radiusSquared);
}
NIER_VERIFY_SPEC(sub_821B5678, 0x821B5678, "r3=ptr:16 r4=ptr:16 f1=f32 fixture=distance_limit");

NIER_DECOMP(sub_82293B30) {
    const uint32_t object = ctx.r3.u32;
    const uint32_t state = ld32(base, object + 408);
    const bool fallback = (state >= 2 && state <= 4) || ld32(base, object + 10360) == 2 || ld8(base, object + 8042) != 0;
    ctx.fpscr.disableFlushMode();
    ctx.f1.f64 = ldf(base, fallback ? 0x820007C0u : object + 2024);
}
NIER_VERIFY_SPEC(sub_82293B30, 0x82293B30, "r3=ptr @r3.408=range:0..6 @r3.10360=range:0..4 @r3.8042=range:0..0x1ffffff");

NIER_DECOMP(sub_823AC8E0) {
    const uint32_t table = ctx.r3.u32;
    ctx.r3.u64 = ld32(base, table) ? ld32(base, ld32(base, table + 8) + ctx.r4.u32 * 96 + 64) : 0;
}
NIER_VERIFY_SPEC(sub_823AC8E0, 0x823AC8E0, "r3=ptr r4=range:0..64 @r3.0=range:0..1 @r3.8=ptr");

static constexpr uint32_t comparisonLevel = 0x820454E0u;

NIER_DECOMP(sub_82269BF0) {
    ctx.fpscr.disableFlushMode();
    ctx.r3.u64 = ldf(base, ctx.r3.u32 + 1904) != ldf(base, comparisonLevel);
}
NIER_VERIFY_SPEC(sub_82269BF0, 0x82269BF0, "r3=ptr");

NIER_DECOMP(sub_821B5298) {
    const uint32_t object = ctx.r3.u32;
    ctx.fpscr.disableFlushMode();
    const float level = ldf(base, comparisonLevel);
    ctx.r3.u64 = ldf(base, object + 1904) > level || ldf(base, object + 436) > level;
}
NIER_VERIFY_SPEC(sub_821B5298, 0x821B5298, "r3=ptr");

NIER_DECOMP(sub_82269C28) {
    const uint32_t object = ctx.r3.u32;
    if (!ld8(base, object + 6594)) {
        ctx.r3.u64 = 0;
        return;
    }
    ctx.fpscr.disableFlushMode();
    ctx.r3.u64 = !(ldf(base, object + 3584) > ldf(base, comparisonLevel));
}
NIER_VERIFY_SPEC(sub_82269C28, 0x82269C28, "r3=ptr");

NIER_DECOMP(sub_82206658) {
    const uint32_t src = (ctx.r4.u32 + 3440) & ~15u;
    std::memmove(base + (ctx.r3.u32 & ~15u), base + src, 16);
}
NIER_VERIFY_SPEC(sub_82206658, 0x82206658, "r3=bptr r4=bptr");

NIER_DECOMP(sub_821B5968) {
    const uint32_t target = ld32(base, ctx.r3.u32 + 2480);
    const uint32_t value = target ? ld32(base, target + 64) : 0;
    ctx.r3.u64 = int32_t(value) > 0;
}
NIER_VERIFY_SPEC(sub_821B5968, 0x821B5968, "r3=ptr @r3.2480=ptr");

NIER_DECOMP(sub_825C37F0) {
    ctx.fpscr.disableFlushMode();
    const float a = ldf(base, ctx.r3.u32), b = ldf(base, ctx.r4.u32);
    ctx.r3.s64 = a < b ? -1 : a > b ? 1 : 0;
}
NIER_VERIFY_SPEC(sub_825C37F0, 0x825C37F0, "r3=ptr r4=ptr");
