#include "particle_math.h"

using namespace nier::guest;

NIER_DECOMP(sub_825CA650) {
    using namespace nier::particle;
    Vector low = zero_w(load(base, 0x820A61D0)), high = zero_w(load(base, 0x820A61C0));
    uint32_t address = ctx.r5.u32;
    if (ctx.r4.s32 > 0) ctx.fpscr.enableFlushMode();
    for (int32_t i = 0; i < ctx.r4.s32; ++i, address += ctx.r6.u32) {
        const auto raw = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base + address));
        const auto order = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL));
        const Vector point = zero_w(simde_mm_castsi128_ps(simde_mm_shuffle_epi8(raw, order)));
        low = simde_mm_min_ps(low, point);
        high = simde_mm_max_ps(high, point);
    }
    store(base, ctx.r3.u32, low);
    store(base, ctx.r3.u32 + 16, high);
}
NIER_VERIFY_SPEC(sub_825CA650, 0x825CA650, "r3=bptr r4=range:0xffffffff..96 r5=bptr r6=range:0..40");

NIER_DECOMP(sub_825B7E08) {
    const uint32_t object = ctx.r3.u32, handle = ctx.r4.u32, index = handle & 0xffff;
    ctx.r3.u64 = 0;
    if (!(handle & 0x04000000u)) return;
    const uint32_t records = ld32(base, object + 28);
    if (!records || index >= ld32(base, object + 36)) return;
    const uint32_t bits = ld32(base, object + 32);
    if (bits && (ld64(base, bits + (index / 64) * 8) & (uint64_t(1) << (index % 64))))
        ctx.r3.u64 = uint64_t(records) + index * 128;
}
NIER_VERIFY_SPEC(sub_825B7E08, 0x825B7E08, "r3=ptr r4=range:0x4000000..0x40000ff @r3.28=ptr @r3.32=ptr @r3.36=range:0..256");

NIER_DECOMP(sub_825B8810) {
    const uint32_t object = ctx.r3.u32, dest = ctx.r4.u32, src = ld32(base, object + 16);
    // The original copies eight bytes at a time; src and dest may overlap.
    for (unsigned off = 0; off < 32; off += 8)
        st64(base, dest + off, ld64(base, src + off));
    st32(base, dest, ld32(base, object));
    st32(base, dest + 16, ld32(base, object + 12));
}
NIER_VERIFY_SPEC(sub_825B8810, 0x825B8810, "r3=ptr r4=bptr @r3.16=ptr");

NIER_DECOMP(sub_82600958) {
    const uint64_t object = ctx.r3.u64;
    ctx.r3.u64 = 0;
    if (!ld32(base, uint32_t(object) + 4) || !ld32(base, uint32_t(object) + 8)) return;
    const uint32_t type = ld32(base, uint32_t(object) + 60);
    if (type >= 1 && type <= 3) ctx.r3.u64 = object + 64;
}
NIER_VERIFY_SPEC(sub_82600958, 0x82600958, "r3=ptr @r3.4=range:0..2 @r3.8=range:0..2 @r3.60=range:0..4");

NIER_DECOMP(sub_82188728) {
    const uint32_t table = ctx.r3.u32;
    const int32_t count = int32_t(ld32(base, table + 4));
    for (int32_t i = 0; i < count; ++i) {
        if (ld16(base, table + 12 + uint32_t(i) * 4) == ctx.r4.u32) {
            ctx.r3.u64 = uint32_t(i);
            return;
        }
    }
    ctx.r3.s64 = -1;
}
NIER_VERIFY_SPEC(sub_82188728, 0x82188728, "r3=ptr r4=u16 fixture=scene_ids");

NIER_DECOMP(sub_8236EF18) {
    const uint32_t lane = ctx.r3.u32;
    const uint32_t address = lane < 4 ? (ctx.r4.u32 & ~15u) + lane * 4 : 0x820454E0u;
    ctx.fpscr.disableFlushMode();
    ctx.f1.f64 = ldf(base, address);
}
NIER_VERIFY_SPEC(sub_8236EF18, 0x8236EF18, "r3=range:0..6 r4=bptr");

NIER_DECOMP(sub_825AE170) {
    const uint32_t dest = ctx.r3.u32 & ~15u, src = ctx.r4.u32 & ~15u;
    for (unsigned off = 0; off < 96; off += 16)
        std::memmove(base + (dest + off), base + (src + off), 16);
}
NIER_VERIFY_SPEC(sub_825AE170, 0x825AE170, "r3=bptr r4=bptr fixture=vector_copy_overlap");

NIER_DECOMP(sub_82336F38) {
    const uint32_t table = ctx.r3.u32 + 65536 + 8388;
    ctx.r3.u64 = ld32(base, table) | ld32(base, table + 4) |
                 ld32(base, table + 8) | ld32(base, table + 12);
}
NIER_VERIFY_SPEC(sub_82336F38, 0x82336F38, "r3=const:0x40010000");

NIER_DECOMP(sub_82592A60) {
    const uint32_t object = ctx.r3.u32;
    ctx.r3.u64 = ld32(base, object) ? ld32(base, object + 32) : 0;
}
NIER_VERIFY_SPEC(sub_82592A60, 0x82592A60, "r3=ptr @r3.0=range:0..1");
