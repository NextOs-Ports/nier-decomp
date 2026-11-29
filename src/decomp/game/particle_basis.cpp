// Orthonormalize the XYZ axes of every particle in a linked chain.
// VMX operations use the lane order of particle_math.h.
#include "particle_math.h"
using namespace nier::particle;

namespace {
Vector crossProduct(Vector a, Vector b) {
    const Vector left = simde_mm_mul_ps(simde_mm_shuffle_ps(a, a, 0x9C), simde_mm_shuffle_ps(b, b, 0x78));
    const Vector right = simde_mm_mul_ps(simde_mm_shuffle_ps(a, a, 0x78), simde_mm_shuffle_ps(b, b, 0x9C));
    return simde_mm_xor_ps(simde_mm_sub_ps(right, left), simde_mm_set1_ps(-0.f));
}
Vector unitAxis(Vector axis) {
    const Vector square = simde_mm_dp_ps(axis, axis, 0xEF);
    const Vector inv = refineInverseLength(square);
    return simde_mm_blend_ps(simde_mm_mul_ps(axis, simde_mm_andnot_ps(
        simde_mm_cmpeq_ps(square, simde_mm_setzero_ps()), inv)), axis, 1);
}
void rebuildBases(PPCContext& ctx, uint8_t* base, unsigned head, unsigned matrixOffset, unsigned link) {
    uint32_t node = ld32(base, ctx.r3.u32 + head);
    if (node) ctx.fpscr.enableFlushMode();
    while (node) {
        const uint32_t matrix = node + matrixOffset;
        const Vector a = zero_w(load(base, matrix + 16)), b = zero_w(load(base, matrix + 32));
        const Vector position = load(base, matrix + 48);
        node = ld32(base, node + link);
        const Vector x = unitAxis(crossProduct(a, b)), z = unitAxis(b);
        store(base, matrix, x);
        store(base, matrix + 16, crossProduct(z, x));
        store(base, matrix + 32, z);
        store(base, matrix + 48, position);
    }
}
} // namespace

NIER_DECOMP(sub_82152740) {
    rebuildBases(ctx, base, 1792, 0, 144);
}
NIER_VERIFY_SPEC(sub_82152740, 0x82152740, "fixture=particle_basis head=1792 matrix=0 link=144 nan=payload");

NIER_DECOMP(sub_8214FFA0) {
    rebuildBases(ctx, base, 1584, 0, 1216);
}
NIER_VERIFY_SPEC(sub_8214FFA0, 0x8214FFA0, "fixture=particle_basis head=1584 matrix=0 link=1216 nan=payload");

NIER_DECOMP(sub_8214EDE0) {
    rebuildBases(ctx, base, 1072, 0, 704);
}
NIER_VERIFY_SPEC(sub_8214EDE0, 0x8214EDE0, "fixture=particle_basis head=1072 matrix=0 link=704 nan=payload");

NIER_DECOMP(sub_8214B620) {
    rebuildBases(ctx, base, 4656, 0, 4288);
}
NIER_VERIFY_SPEC(sub_8214B620, 0x8214B620, "fixture=particle_basis head=4656 matrix=0 link=4288 nan=payload");

NIER_DECOMP(sub_82153A08) {
    rebuildBases(ctx, base, 5472, 0, 144);
}
NIER_VERIFY_SPEC(sub_82153A08, 0x82153A08, "fixture=particle_basis head=5472 matrix=0 link=144 nan=payload");

NIER_DECOMP(sub_8214DA18) {
    rebuildBases(ctx, base, 28768, 0, 1760);
}
NIER_VERIFY_SPEC(sub_8214DA18, 0x8214DA18, "fixture=particle_basis head=28768 matrix=0 link=1760 nan=payload");

NIER_DECOMP(sub_82154BA8) {
    rebuildBases(ctx, base, 20832, 0, 144);
}
NIER_VERIFY_SPEC(sub_82154BA8, 0x82154BA8, "fixture=particle_basis head=20832 matrix=0 link=144 nan=payload");

NIER_DECOMP(sub_82151160) {
    rebuildBases(ctx, base, 2608, 0, 2240);
}
NIER_VERIFY_SPEC(sub_82151160, 0x82151160, "fixture=particle_basis head=2608 matrix=0 link=2240 nan=payload");

NIER_DECOMP(sub_8214C810) {
    rebuildBases(ctx, base, 7456, 0, 1760);
}
NIER_VERIFY_SPEC(sub_8214C810, 0x8214C810, "fixture=particle_basis head=7456 matrix=0 link=1760 nan=payload");

NIER_DECOMP(sub_82158740) {
    rebuildBases(ctx, base, 1120, 16, 176);
}
NIER_VERIFY_SPEC(sub_82158740, 0x82158740, "fixture=particle_basis head=1120 matrix=16 link=176 nan=payload");

NIER_DECOMP(sub_8215AAA8) {
    rebuildBases(ctx, base, 12640, 16, 176);
}
NIER_VERIFY_SPEC(sub_8215AAA8, 0x8215AAA8, "fixture=particle_basis head=12640 matrix=16 link=176 nan=payload");

NIER_DECOMP(sub_82157058) {
    rebuildBases(ctx, base, 544, 16, 176);
}
NIER_VERIFY_SPEC(sub_82157058, 0x82157058, "fixture=particle_basis head=544 matrix=16 link=176 nan=payload");

NIER_DECOMP(sub_82159938) {
    rebuildBases(ctx, base, 3424, 16, 176);
}
NIER_VERIFY_SPEC(sub_82159938, 0x82159938, "fixture=particle_basis head=3424 matrix=16 link=176 nan=payload");

NIER_DECOMP(sub_82169248) {
    rebuildBases(ctx, base, 25888, 16, 6368);
}
NIER_VERIFY_SPEC(sub_82169248, 0x82169248, "fixture=particle_basis head=25888 matrix=16 link=6368 nan=payload");

NIER_DECOMP(sub_8216A440) {
    rebuildBases(ctx, base, 26848, 16, 3296);
}
NIER_VERIFY_SPEC(sub_8216A440, 0x8216A440, "fixture=particle_basis head=26848 matrix=16 link=3296 nan=payload");

// Centroid and enclosing radius for a strided array of unaligned points.
NIER_DECOMP(sub_825CB090) {
    const int32_t count = ctx.r4.s32;
    const uint32_t start = ctx.r5.u32, stride = ctx.r6.u32;
    const Vector zero = simde_mm_setzero_ps();
    auto pointAt = [&](uint32_t address) {
        const auto raw = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base + address));
        const auto mask = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL));
        return zero_w(simde_mm_castsi128_ps(simde_mm_shuffle_epi8(raw, mask)));
    };
    ctx.fpscr.enableFlushMode();
    Vector total = zero;
    uint32_t address = start;
    for (int32_t i = 0; i < count; ++i, address += stride)
        total = simde_mm_add_ps(total, pointAt(address));
    ctx.fpscr.disableFlushMode();
    const volatile float reciprocal = float(double(ldf(base, 0x820007A4)) / float(count));
    ctx.fpscr.enableFlushMode();
    const Vector center = zero_w(simde_mm_mul_ps(total, simde_mm_set1_ps(reciprocal)));
    Vector farthest = simde_mm_set1_ps(-1.f);
    address = start;
    for (int32_t i = 0; i < count; ++i, address += stride) {
        const Vector delta = simde_mm_sub_ps(pointAt(address), center);
        const Vector square = simde_mm_dp_ps(delta, delta, 0xEF);
        if (simde_mm_cvtss_f32(square) > simde_mm_cvtss_f32(farthest)) farthest = square;
    }
    const Vector radius = simde_mm_andnot_ps(simde_mm_cmpeq_ps(farthest, zero),
        simde_mm_mul_ps(farthest, refineInverseLength(farthest)));
    store(base, ctx.r3.u32, simde_mm_blend_ps(center, radius, 1));
}
NIER_VERIFY_SPEC(sub_825CB090, 0x825CB090, "r3=bptr r4=range:0xffffffff..64 r5=bptr r6=range:0..48 nan=payload");
