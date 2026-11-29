#include "particle_math.h"
#include <bit>

using namespace nier::guest;
using nier::particle::load;
using nier::particle::store;
using nier::particle::Vector;

namespace {
uint16_t keyTime(double tick) {
    if (std::isnan(tick) || tick <= -0x1p63 || tick == 0x1p63)
        return 0;
    if (tick > 0x1p63)
        return UINT16_MAX;
    return uint16_t(int64_t(tick));
}

// Start at the previous key when possible. Keep the guest's distinct duplicate
// key rules for forward and backward playback.
uint64_t findKey(const uint8_t *base, uint32_t track, uint16_t hint, double tick) {
    const uint32_t count = ld16(base, track), keys = track + 2;
    const uint16_t time = keyTime(tick);
    uint64_t index = hint;
    if (index >= count) {
        const int64_t last = int64_t(count) - 1;
        const float end = ld16(base, keys + count * 2 - 2);
        const float ratio = float(last) / end;
        index = fctiwz(float(double(ratio) * tick));
        if (int32_t(index) >= int32_t(count))
            index = uint64_t(last);
    }
    uint32_t pos = keys + uint32_t(index) * 2;
    if (time > ld16(base, pos)) {
        for (++index, pos += 2; int32_t(index) < int32_t(count); ++index, pos += 2)
            if (time < ld16(base, pos))
                return index - 1;
        return uint64_t(int64_t(count) - 1);
    }
    while (int32_t(index) >= 0) {
        const uint16_t value = ld16(base, pos);
        if (time >= value)
            return index && ld16(base, pos - 2) == value ? index - 1 : index;
        if (!index)
            break;
        --index;
        pos -= 2;
    }
    return 0;
}

Vector rotationKey(const uint8_t *base, uint32_t addr, Vector scale, Vector bias) {
    auto unpack = [&](unsigned lane) {
        const int16_t component = int16_t(ld16(base, addr + 2 * lane));
        return std::bit_cast<float>(std::bit_cast<int32_t>(3.f) + component);
    };
    const auto packed = simde_mm_set_ps(unpack(0), unpack(1), unpack(2), unpack(3));
    return simde_mm_add_ps(simde_mm_mul_ps(packed, scale), bias);
}
} // namespace

NIER_DECOMP(sub_8218D120) {
    ctx.fpscr.disableFlushMode();
    ctx.r3.u64 = findKey(base, ctx.r5.u32, ctx.r6.u16, ctx.f1.f64);
}
NIER_VERIFY_SPEC(sub_8218D120, 0x8218D120, "fixture=rotation_keys");

// Decode a signed 16-bit rotation key and interpolate toward the same
// hemisphere of the following quaternion. The return value is the key hint
// for the next animation update.
NIER_DECOMP(sub_8218D330) {
    const uint32_t clip = ctx.r3.u32, dest = ctx.r4.u32;
    const uint32_t table = clip + ld32(base, clip + 148);
    const uint32_t relative = ld32(base, table + 4 * ctx.r5.u32), track = table + relative;
    if (!relative || !track) {
        ctx.r3.s64 = -1;
        return;
    }
    ctx.fpscr.disableFlushMode();
    const uint32_t index = uint32_t(findKey(base, track, ctx.r7.u16, ctx.f1.f64));
    const uint32_t data = track + ((2u * (ld16(base, track) + 2)) & 0x1fffcu) + 8 * index;
    const auto scale = load(base, 0x82018310), bias = load(base, 0x82018320);
    ctx.fpscr.enableFlushMode();
    const auto first = rotationKey(base, data, scale, bias);
    store(base, dest, first);
    const uint32_t time = track + 2 * (index + 1);
    const float start = ld16(base, time), end = ld16(base, time + 2);
    const int last = int(ld16(base, clip + 4)) - 1;
    if (start < float(last) && start != end) {
        ctx.fpscr.disableFlushMode();
        const float t = float(ctx.f1.f64 - double(start)) / (end - start);
        if (t > ldf(base, 0x8200edf0)) {
            ctx.fpscr.enableFlushMode();
            auto second = rotationKey(base, data + 8, scale, bias);
            if (simde_mm_cvtss_f32(simde_mm_dp_ps(first, second, 0xff)) < 0.f)
                second = simde_mm_xor_ps(second, simde_mm_set1_ps(-0.f));
            const auto q =
                simde_mm_add_ps(simde_mm_mul_ps(simde_mm_sub_ps(second, first), simde_mm_set1_ps(t)), first);
            const auto sq = simde_mm_dp_ps(q, q, 0xff);
            auto inv = simde_mm_div_ps(simde_mm_set1_ps(1.f), simde_mm_sqrt_ps(sq));
            const auto half = simde_mm_set1_ps(.5f);
            const auto correction =
                simde_mm_sub_ps(half, simde_mm_mul_ps(simde_mm_mul_ps(sq, half), simde_mm_mul_ps(inv, inv)));
            inv = simde_mm_andnot_ps(simde_mm_cmpeq_ps(sq, simde_mm_setzero_ps()),
                                     simde_mm_add_ps(inv, simde_mm_mul_ps(inv, correction)));
            store(base, dest, simde_mm_mul_ps(q, inv));
        }
    }
    ctx.r3.u64 = uint16_t(index);
}
NIER_VERIFY_SPEC(sub_8218D330, 0x8218D330, "fixture=rotation_keys nan=payload");

// Translation keys store XYZ triples immediately after the padded time table.
static void sampleVectorTrack(PPCContext& ctx,uint8_t* base,unsigned tableOffset) {
    const uint32_t clip = ctx.r3.u32, destination = ctx.r4.u32;
    const uint32_t offsetTable = ld32(base, clip + tableOffset), table = clip + offsetTable;
    if (tableOffset == 156 && (!offsetTable || !table)) {
        ctx.r3.s64 = -1;
        return;
    }
    const uint32_t offset = ld32(base, table + ctx.r5.u32 * 4), track = table + offset;
    if (!offset || !track) {
        ctx.r3.s64 = -1;
        return;
    }
    ctx.fpscr.disableFlushMode();
    const uint32_t index = uint32_t(findKey(base, track, ctx.r7.u16, ctx.f1.f64));
    const uint32_t data = track + ((ld16(base, track) + 2u) / 2 + index * 3) * 4;
    auto xyz = [&](uint32_t addr) {
        const auto bytes = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base + addr));
        return nier::particle::zero_w(simde_mm_castsi128_ps(simde_mm_shuffle_epi8(bytes,
            simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL)))));
    };
    const Vector first = xyz(data);
    store(base, destination, first);
    const uint32_t time = track + (index + 1) * 2;
    const float start = ld16(base, time), end = ld16(base, time + 2);
    if (start < int(ld16(base, clip + 4)) - 1 && start != end) {
        const float factor = float(ctx.f1.f64 - double(start)) / (end - start);
        if (factor > ldf(base, 0x8200EDF0)) {
            ctx.fpscr.enableFlushMode();
            store(base, destination, simde_mm_add_ps(first, simde_mm_mul_ps(
                simde_mm_sub_ps(xyz(data + 12), first), simde_mm_set1_ps(factor))));
        }
    }
    ctx.r3.u64 = uint16_t(index);
}
NIER_DECOMP(sub_8218D670) { sampleVectorTrack(ctx,base,156); }
NIER_VERIFY_SPEC(sub_8218D670, 0x8218D670, "fixture=translation_keys nan=payload");
NIER_DECOMP(sub_8218D508) { sampleVectorTrack(ctx,base,152); }
NIER_VERIFY_SPEC(sub_8218D508, 0x8218D508, "fixture=translation_keys nan=payload");

// The curve either has 32 uniformly spaced values or interleaved time/value keys.
NIER_DECOMP(sub_82214578) {
    const uint32_t curve = ctx.r3.u32, sample = ctx.r4.u32;
    ctx.fpscr.disableFlushMode();
    if (ctx.r4.s32 >= 31) {
        ctx.f1.f64 = ldf(base, curve + 128);
        return;
    }
    const uint32_t count = ld32(base, curve);
    const double one = ldf(base, 0x820007A4);
    if (int32_t(count) <= 0) {
        const double right = ldf(base, curve + (sample+2)*4), left = ldf(base, curve + (sample+1)*4);
        const double w = float(one - ctx.f1.f64), term = float(right * ctx.f1.f64);
        ctx.f1.f64 = float(std::fma(left, w, term));
        return;
    }
    const double tick = float(double(float(ctx.r4.s32)) + ctx.f1.f64);
    const double time = float(tick * ldf(base, 0x8200EDE4));
    const int32_t end = int32_t(count * 2);
    for (int32_t j = 2; j < end; j += 2) {
        const uint32_t key = curve + uint32_t(j)*4;
        const double nextTime = ldf(base, key+4);
        if (time > nextTime) continue;
        const double leftTime = ldf(base, key-4);
        const double weight = float(double(float(nextTime - time)) / float(nextTime - leftTime));
        const double left = ldf(base, key), right = ldf(base, key+8);
        ctx.f1.f64 = float(std::fma(right, double(float(one - weight)), double(float(left * weight))));
        return;
    }
    ctx.f1.f64 = ldf(base, curve + count*4);
}
NIER_VERIFY_SPEC(sub_82214578, 0x82214578, "fixture=sampled_curve nan=payload");
