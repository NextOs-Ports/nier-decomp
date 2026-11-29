#include "particle_math.h"
#include <algorithm>

using namespace nier::guest;

// A política de threads (port/src/thread_policy.cpp, MAESTRO) dá prioridade à lógica quando ela se declara.
// 825C3C20 só roda na thread de lógica, várias vezes por quadro na gameplay (perfil da vila no PC, 29/11).
extern "C" __attribute__((weak)) void nier_declare_logic();

namespace {
using nier::particle::load;
using nier::particle::Vector;

Vector xyz(Vector v) { return simde_mm_blend_ps(v, simde_mm_setzero_ps(), 1); }
Vector absolute(Vector v) { return simde_mm_andnot_ps(simde_mm_set1_ps(-0.f), v); }
Vector yzx(Vector v) { return simde_mm_shuffle_ps(v, v, 0x9c); }
Vector zxy(Vector v) { return simde_mm_shuffle_ps(v, v, 0x78); }
bool outside(Vector distance, Vector radius) {
    return (simde_mm_movemask_ps(simde_mm_cmpgt_ps(absolute(distance), radius)) & 14) != 0;
}

struct Segment {
    Vector midpoint, half, padded;
    bool intersects(Vector low, Vector high) const {
        const auto center = xyz(simde_mm_mul_ps(simde_mm_add_ps(low, high), simde_mm_set1_ps(.5f)));
        const auto extent = simde_mm_sub_ps(high, center);
        const auto delta = simde_mm_sub_ps(midpoint, center);
        if (outside(delta, simde_mm_add_ps(extent, padded)))
            return false;
        const auto cross =
            simde_mm_sub_ps(simde_mm_mul_ps(yzx(half), zxy(delta)), simde_mm_mul_ps(zxy(half), yzx(delta)));
        const auto limit = simde_mm_add_ps(simde_mm_mul_ps(zxy(extent), yzx(padded)),
                                           simde_mm_mul_ps(yzx(extent), zxy(padded)));
        return !outside(cross, limit);
    }
};

float inverse(float n) {
    float r = 1.f / n;
    // Two refinements keep points on cell boundaries in the guest's cell.
    for (unsigned i = 0; i < 2; ++i)
        r += (1.f - n * r) * r;
    return r;
}
struct Axis {
    float start, end, invDelta;
    int step;
};
struct CellAxis {
    uint32_t cell, end;
    float next, increment;
};
CellAxis gridAxis(const Axis &axis, float size, bool shifted) {
    const float offset = shifted ? -(size * .25f) : 0.f;
    const float start = axis.start + offset, end = axis.end + offset;
    const float scale = inverse(size);
    const float cell = std::floor(start * scale);
    const float low = cell * size;
    const float distance = axis.start > axis.end ? start - low : (low + size) - start;
    return {fctiwz(cell), fctiwz(std::floor(end * scale)), distance * axis.invDelta, size * axis.invDelta};
}
Axis makeAxis(float start, float end) {
    const float delta = std::abs(end - start);
    return {start, end, inverse(std::max(delta, 1e-6f)), int(end > start) - int(start > end)};
}
} // namespace

// Sweep a segment through the X/Z spatial hash. Four offset grids share the
// visit stamps. Test the segment against each box before appending its address.
NIER_DECOMP(sub_825C3C20) {
    static thread_local bool declared = false;
    if (!declared) [[unlikely]] {
        declared = true;
        if (nier_declare_logic)
            nier_declare_logic();
    }
    const uint32_t grid = ctx.r3.u32, ray = ctx.r4.u32 & ~15u, slot = ctx.r5.u32 * 4;
    const uint32_t count = ld32(base, grid + 100) + slot;
    const uint32_t result = ld32(base, ld32(base, grid + 120) + slot);
    st32(base, count, 0);
    st32(base, grid + 104, 0);
    st32(base, grid + 108, 0);
    st32(base, grid, 0);
    if (!ld32(base, grid + 52)) {
        ctx.r3.u64 = 0;
        return;
    }
    ctx.fpscr.enableFlushMode();
    const auto origin4 = load(base, ray);
    const auto factor = simde_mm_shuffle_ps(origin4, origin4, 0);
    const auto origin = xyz(origin4), direction = load(base, ray + 16);
    const auto end = simde_mm_add_ps(origin, xyz(simde_mm_mul_ps(direction, factor)));
    const auto half = xyz(simde_mm_mul_ps(direction, simde_mm_mul_ps(factor, simde_mm_set1_ps(.5f))));
    const Segment segment{simde_mm_add_ps(origin, half), half,
                          simde_mm_add_ps(absolute(half), simde_mm_set1_ps(.0001f))};
    float p[4], q[4];
    simde_mm_storeu_ps(p, origin);
    simde_mm_storeu_ps(q, end);
    const Axis x = makeAxis(p[3], q[3]), z = makeAxis(p[1], q[1]);
    float cellX = ldf(base, (grid + 16) & ~15u), cellZ = ldf(base, ((grid + 16) & ~15u) + 8);
    uint64_t enabled = ld64(base, grid + 56);
    st32(base, grid + 96, ld32(base, grid + 96) + 1);
    uint32_t tested = 0, levelHash = 0;
    for (int level = 0; enabled && level < int32_t(ld32(base, grid + 68)); ++level) {
        if (enabled & 1) {
            for (unsigned corner = 0; corner < 4; ++corner) {
                auto a = gridAxis(x, cellX, corner & 1);
                auto b = gridAxis(z, cellZ, corner & 2);
                for (;;) {
                    const uint32_t bins = ld32(base, grid + 72);
                    const uint32_t hash = levelHash - a.cell * 0x72594cbdu - b.cell * 0x27e9c7bfu;
                    const uint32_t bucket = (bins ? hash % bins : hash) * 4;
                    const uint32_t stamp = ld32(base, grid + 96);
                    const uint32_t mark = ld32(base, grid + 112) + bucket;
                    if (ld32(base, mark) != stamp) {
                        st32(base, mark, stamp);
                        // Lista ligada fria: o A35 é em ordem, então o próximo nó é pedido antes do teste deste.
                        for (uint32_t node = ld32(base, ld32(base, grid + 88) + bucket), next; node; node = next) {
                            next = ld32(base, node + 32);
                            __builtin_prefetch(base + next);
                            ++tested;
                            if (segment.intersects(load(base, node & ~15u), load(base, (node + 16) & ~15u))) {
                                st32(base, result + ld32(base, count) * 4, node);
                                st32(base, count, ld32(base, count) + 1);
                            }
                        }
                    }
                    if (a.next > b.next) {
                        if (b.cell == b.end)
                            break;
                        b.cell += z.step;
                        b.next += b.increment;
                    } else {
                        if (a.cell == a.end)
                            break;
                        a.cell += x.step;
                        a.next += a.increment;
                    }
                }
            }
        }
        enabled >>= 1;
        levelHash += 0xcb1ab31fu;
        cellX *= 2;
        cellZ *= 2;
    }
    ctx.fpscr.disableFlushMode();
    st32(base, grid, tested);
    ctx.r3.u64 = ld32(base, count);
}
NIER_VERIFY_SPEC(sub_825C3C20, 0x825C3C20, "fixture=spatial_hash");
