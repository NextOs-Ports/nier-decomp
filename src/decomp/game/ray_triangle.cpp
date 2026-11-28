#include "particle_math.h"

using namespace nier::guest;
using nier::particle::load;
using nier::particle::store;
using nier::particle::Vector;
DECLARE_REX_FUNC(sub_825BD918);

namespace {
Vector cross3(Vector a, Vector b) {
    const auto yz = simde_mm_mul_ps(simde_mm_shuffle_ps(a, a, 0x9c), simde_mm_shuffle_ps(b, b, 0x78));
    const auto zy = simde_mm_mul_ps(simde_mm_shuffle_ps(a, a, 0x78), simde_mm_shuffle_ps(b, b, 0x9c));
    return simde_mm_xor_ps(simde_mm_sub_ps(zy, yz), simde_mm_set1_ps(-0.f));
}
Vector dot3(Vector a, Vector b) { return simde_mm_dp_ps(a, b, 0xef); }
bool allGreater(Vector a, Vector b) { return simde_mm_movemask_ps(simde_mm_cmpgt_ps(a, b)) == 15; }
enum class RayResult { Miss, Hit, Coplanar };
struct TriangleHit {
    Vector distance, u, v;
};
template <class Origin, class Range>
RayResult testTriangle(Origin getOrigin, Vector direction, Vector a, Vector b, Vector c, Range getRange,
                       TriangleHit &hit) {
    const auto ab = simde_mm_sub_ps(b, a), ac = simde_mm_sub_ps(c, a);
    const auto p = cross3(direction, ac), determinant = dot3(ab, p);
    const auto zero = simde_mm_setzero_ps(), one = simde_mm_set1_ps(1.f);
    if (allGreater(zero, determinant))
        return RayResult::Miss;
    const auto origin = getOrigin();
    if (allGreater(simde_mm_set1_ps(1e-6f), determinant)) {
        const auto plane = dot3(cross3(ab, ac), simde_mm_sub_ps(a, origin));
        if (allGreater(simde_mm_andnot_ps(simde_mm_set1_ps(-0.f), plane), zero))
            return RayResult::Miss;
        return RayResult::Coplanar;
    }
    const auto t = simde_mm_sub_ps(origin, a), u = dot3(t, p);
    if (allGreater(zero, u) || allGreater(u, determinant))
        return RayResult::Miss;
    const auto q = cross3(t, ab), v = dot3(direction, q);
    if (allGreater(zero, v) || allGreater(simde_mm_add_ps(u, v), determinant))
        return RayResult::Miss;
    auto inverse = simde_mm_div_ps(one, determinant);
    for (unsigned i = 0; i < 2; ++i) {
        const auto error = simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(determinant, inverse), one),
                                           simde_mm_set1_ps(-0.f));
        inverse = simde_mm_add_ps(simde_mm_mul_ps(error, inverse), inverse);
    }
    const auto distance = simde_mm_mul_ps(dot3(ac, q), inverse);
    if (allGreater(zero, distance) || allGreater(distance, getRange()))
        return RayResult::Miss;
    hit = {distance, simde_mm_mul_ps(u, inverse), simde_mm_mul_ps(v, inverse)};
    return RayResult::Hit;
}

} // namespace

// One-sided ray/triangle intersection. Each successful hit produces a splatted
// ray distance and two barycentric coordinates. Coplanar rays use the guest's
// two-dimensional intersection routine with local copies of all six inputs.
NIER_DECOMP(sub_825BDD28) {
    ctx.fpscr.enableFlushMode();
    const uint32_t startPtr = ctx.r3.u32 & ~15u;
    const auto direction = load(base, ctx.r4.u32 & ~15u);
    const auto a = load(base, ctx.r6.u32 & ~15u), b = load(base, ctx.r7.u32 & ~15u);
    const auto c = load(base, ctx.r8.u32 & ~15u);
    TriangleHit hit;
    const auto getOrigin = [&] { return load(base, startPtr); };
    const auto getRange = [&] { return load(base, ctx.r5.u32); };
    const auto result = testTriangle(getOrigin, direction, a, b, c, getRange, hit);
    ctx.r3.u64 = 0;
    if (result == RayResult::Miss)
        return;
    if (result == RayResult::Coplanar) {
        const auto origin = getOrigin();
        const auto range = load(base, ctx.r5.u32 & ~15u);
        const uint32_t thirdOut = ld32(base, ctx.r1.u32 + 84);
        GuestFrame frame(ctx, base, 208);
        store(base, frame.slot(96), c);
        store(base, frame.slot(112), b);
        store(base, frame.slot(128), a);
        store(base, frame.slot(144), range);
        store(base, frame.slot(160), direction);
        store(base, frame.slot(176), origin);
        st32(base, frame.slot(84), thirdOut);
        ctx.r3.u64 = frame.slot(176);
        ctx.r4.u64 = frame.slot(160);
        ctx.r5.u64 = frame.slot(144);
        ctx.r6.u64 = frame.slot(128);
        ctx.r7.u64 = frame.slot(112);
        ctx.r8.u64 = frame.slot(96);
        sub_825BD918(ctx, base);
        return;
    }
    const uint32_t thirdOut = ld32(base, ctx.r1.u32 + 84) & ~15u;
    store(base, ctx.r9.u32 & ~15u, hit.distance);
    store(base, ctx.r10.u32 & ~15u, hit.u);
    store(base, thirdOut, hit.v);
    ctx.r3.u64 = 1;
}
NIER_VERIFY_SPEC(sub_825BDD28, 0x825BDD28, "fixture=ray_triangle nan=payload");

DECLARE_REX_FUNC(sub_825BDD28);

namespace {
Vector point3(const uint8_t *base, uint32_t address) {
    return simde_mm_set_ps(ldf(base, address), ldf(base, address + 4), ldf(base, address + 8), 0.f);
}
void writePoint(uint8_t *base, uint32_t dst, Vector v) {
    float p[4];
    simde_mm_storeu_ps(p, v);
    for (unsigned i = 0; i < 3; ++i)
        stf(base, dst + 4 * i, p[3 - i]);
}
template <unsigned Axis> Vector scaleAxis(Vector row, Vector vector) {
    constexpr unsigned lane = 3 - Axis;
    return simde_mm_mul_ps(row, simde_mm_shuffle_ps(vector, vector, 0x55 * lane));
}
Vector rotate(const uint8_t *base, uint32_t matrix, Vector v) {
    const auto xy =
        simde_mm_add_ps(scaleAxis<1>(load(base, matrix + 16), v), scaleAxis<0>(load(base, matrix), v));
    return simde_mm_blend_ps(simde_mm_add_ps(scaleAxis<2>(load(base, matrix + 32), v), xy),
                             simde_mm_setzero_ps(), 1);
}
Vector transformPoint(const uint8_t *base, uint32_t matrix, Vector v) {
    const auto xz =
        simde_mm_add_ps(scaleAxis<2>(load(base, matrix + 32), v), scaleAxis<0>(load(base, matrix), v));
    const auto yw = simde_mm_add_ps(load(base, matrix + 48), scaleAxis<1>(load(base, matrix + 16), v));
    return simde_mm_blend_ps(simde_mm_add_ps(xz, yw), simde_mm_setzero_ps(), 1);
}
Vector faceNormal(Vector ab, Vector ac) {
    const auto normal = cross3(ab, ac);
    const auto length = dot3(normal, normal), zero = simde_mm_setzero_ps();
    const auto half = simde_mm_set1_ps(.5f);
    auto inv = simde_mm_div_ps(simde_mm_set1_ps(1.f), simde_mm_sqrt_ps(length));
    const auto error =
        simde_mm_sub_ps(half, simde_mm_mul_ps(simde_mm_mul_ps(half, length), simde_mm_mul_ps(inv, inv)));
    inv = simde_mm_andnot_ps(simde_mm_cmpeq_ps(zero, length),
                             simde_mm_add_ps(inv, simde_mm_mul_ps(inv, error)));
    return simde_mm_blend_ps(simde_mm_mul_ps(normal, inv), normal, 1);
}
} // namespace

// Find the nearest triangle across the candidate meshes. The optional bound
// array is sorted, so the traversal stops when the next mesh cannot be closer.
NIER_DECOMP(sub_825BF150) {
    GuestFrame frame(ctx, base, 432);
    const uint32_t ray = ctx.r3.u32, meshes = ctx.r5.u32, bounds = ctx.r6.u32, hit = ctx.r7.u32;
    st32(base, frame.slot(476), bounds);
    const int32_t count = ctx.r4.s32;
    ctx.fpscr.enableFlushMode();
    const auto origin = point3(base, ray), direction = point3(base, ray + 12);
    const auto limit = simde_mm_set1_ps(ldf(base, ray + 24));
    float best = ldf(base, hit + 4);
    uint32_t bestMesh = 0, bestTriangle = 0, bestMaterial = 0;
    auto weights = simde_mm_setzero_ps(), normal = weights;
    bool found = false;
    for (int32_t i = 0; i < count; ++i) {
        if (bounds && !(best > ldf(base, bounds + 4u * uint32_t(i))))
            break;
        const uint32_t group = meshes + 32u * uint32_t(i);
        const uint32_t transform = ld32(base, group + 16), indices = ld32(base, group + 20),
                       vertices = ld32(base, group + 24);
        const int32_t triangles = int32_t(ld32(base, group + 8));
        auto localOrigin = origin, localDir = direction;
        if (transform) {
            localOrigin = transformPoint(base, transform + 64, origin);
            localDir = rotate(base, transform + 64, direction);
        }
        if (triangles <= 0)
            continue;
        store(base, frame.slot(160), localOrigin);
        store(base, frame.slot(208), localDir);
        store(base, frame.slot(240), limit);
        bool foundHere = false;
        for (int32_t j = 0; j < triangles; ++j) {
            const uint32_t face = indices + 8u * uint32_t(j);
            const auto a = point3(base, vertices + 12 * ld16(base, face));
            const auto b = point3(base, vertices + 12 * ld16(base, face + 2));
            const auto c = point3(base, vertices + 12 * ld16(base, face + 4));
            TriangleHit intersection;
            const auto result = testTriangle([&] { return localOrigin; }, localDir, a, b, c,
                                             [&] { return limit; }, intersection);
            ctx.r3.u64 = result == RayResult::Hit;
            if (result == RayResult::Miss)
                continue;
            if (result == RayResult::Coplanar) {
                store(base, frame.slot(144), a);
                store(base, frame.slot(176), b);
                store(base, frame.slot(112), c);
                ctx.r3.u64 = frame.slot(160);
                ctx.r4.u64 = frame.slot(208);
                ctx.r5.u64 = frame.slot(240);
                ctx.r6.u64 = frame.slot(144);
                ctx.r7.u64 = frame.slot(176);
                ctx.r8.u64 = frame.slot(112);
                ctx.r9.u64 = frame.slot(192);
                ctx.r10.u64 = frame.slot(224);
                st32(base, frame.slot(84), frame.slot(256));
                sub_825BDD28(ctx, base);
                if (ctx.r3.u32 != 1)
                    continue;
                intersection = {load(base, frame.slot(192)), load(base, frame.slot(224)),
                                load(base, frame.slot(256))};
            }
            const float dist = simde_mm_cvtss_f32(intersection.distance);
            if (dist < 0 || !(dist < best))
                continue;
            best = dist;
            bestTriangle = j;
            bestMaterial = ld16(base, face + 6);
            const float u = simde_mm_cvtss_f32(intersection.u), v = simde_mm_cvtss_f32(intersection.v);
            weights = simde_mm_set_ps(u, v, (1.f - u) - v, 0.f);
            normal = faceNormal(simde_mm_sub_ps(b, a), simde_mm_sub_ps(c, a));
            found = foundHere = true;
        }
        if (foundHere) {
            bestMesh = ld32(base, group);
            const uint32_t world = ld32(base, group + 16);
            if (world)
                normal = rotate(base, world, normal);
        }
    }
    if (found) {
        stf(base, hit + 4, best);
        st16(base, hit, 0xffff);
        writePoint(base, hit + 8,
                   simde_mm_add_ps(origin, simde_mm_mul_ps(direction, simde_mm_set1_ps(best))));
        writePoint(base, hit + 20, normal);
        st32(base, hit + 32, bestMesh);
        st16(base, hit + 36, uint16_t(bestTriangle));
        st16(base, hit + 38, uint16_t(bestMaterial));
        writePoint(base, hit + 40, weights);
    }
    st16(base, hit + 2, ld16(base, hit + 2) + 1);
}
NIER_VERIFY_SPEC(sub_825BF150, 0x825BF150, "fixture=ray_meshes nan=payload");
