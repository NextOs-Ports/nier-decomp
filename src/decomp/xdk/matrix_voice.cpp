#include <nier/decomp.h>
#include "audio_fast.h"
#include <cmath>

using namespace nier::guest;
DECLARE_REX_FUNC(sub_824F3FD8);
DECLARE_REX_FUNC(sub_824F3F30);
DECLARE_REX_FUNC(sub_824E00C8);

// Gain ramp for an eight-sample block. The guest processes a full final block.
NIER_DECOMP(sub_824F3FD8) {
    if (!ctx.r5.u32) return;
    ctx.fpscr.disableFlushMode();
    const uint32_t src = ctx.r4.u32, dst = ctx.r3.u32;
    const uint64_t end = (uint64_t(ctx.r5.u32) + 7) & ~uint64_t(7);
    if (nier::audio_fast::on() && (dst <= src || uint64_t(dst) >= uint64_t(src) + 4 * end) &&
        src + 4 * end <= (1ull << 32) && dst + 4 * end <= (1ull << 32)) {
        nier::audio_fast::ramp(base + dst, base + src, float(ctx.f1.f64), float(ctx.f2.f64), uint32_t(end));
        ctx.r3.u64 = uint64_t(uint32_t(dst + 4*end - 4)) + 4;
        ctx.r4.u64 = uint64_t(uint32_t(src + 4*end - 4)) + 4;
        return;
    }
    for (uint64_t i = 0; i < end; ++i) {
        const float gain = float(std::fma(double(float(uint32_t(i))), ctx.f1.f64, ctx.f2.f64));
        const uint32_t offset = uint32_t(i * 4);
        stf(base, dst + offset, float(std::fma(double(gain), double(ldf(base, src + offset)),
                                               double(ldf(base, dst + offset)))));
    }
    ctx.r3.u64 = uint64_t(uint32_t(dst + 4*end - 4)) + 4;
    ctx.r4.u64 = uint64_t(uint32_t(src + 4*end - 4)) + 4;
}
NIER_VERIFY_SPEC(sub_824F3FD8, 0x824F3FD8, "r3=ptr r4=ptr r5=range:0..257 f1=f32 f2=f32 nan=payload fixture=mix_alias");

NIER_DECOMP(sub_824F4520) {
    const uint32_t output = ctx.r4.u32, voice = ctx.r5.u32;
    GuestFrame frame(ctx, base, 4448);
    const uint32_t packet = frame.slot(96);
    st32(base, packet + 64, 8);
    st32(base, packet + 68, 0);
    st32(base, packet + 72, 128);
    st32(base, packet + 76, ld32(base, 0x8200C2BC));
    std::memset(base + (packet + 80), 0, 16);
    for (unsigned ch = 0; ch < 8; ++ch)
        st32(base, packet + 4*ch, frame.slot(192 + ch*516));
    ctx.r3.u64 = ld32(base, voice);
    ctx.r4.u64 = packet;
    call_virtual(ctx, base, ctx.r3.u32, 0);
    if (ld32(base, packet + 68)) {
        ctx.fpscr.disableFlushMode();
        const float unity = ldf(base, 0x820007A4), high = ldf(base, 0x8200072C);
        const float low = ldf(base, 0x82089484);
        auto mix = [&](uint32_t src, unsigned ch, uint32_t current, bool aux) {
            if (ch >= ld32(base, output + 64)) return;
            const uint32_t dst = ld32(base, output + ch*4), samples = ld32(base, output + 72);
            ctx.r3.u64 = dst;
            ctx.r5.u64 = samples;
            if (!dst) return;
            ctx.fpscr.disableFlushMode();
            ctx.f1.f64 = ldf(base, current);
            ctx.f2.f64 = ldf(base, current + 288);
            if (ctx.f1.f64 != ctx.f2.f64) {
                const double delta = float(ctx.f1.f64 - ctx.f2.f64);
                ctx.f1.f64 = float(delta / float(ld32(base, packet + 72)));
                ctx.r4.u64 = src;
                sub_824F3FD8(ctx, base);
                st8(base, output + 80 + ch, 1);
                st32(base, current + 288, ld32(base, current));
            } else if (aux || !(ctx.f1.f64 > low && ctx.f1.f64 < high)) {
                ctx.r4.u64 = src;
                if (ctx.f1.f64 == unity) sub_824E00C8(ctx, base);
                else sub_824F3F30(ctx, base);
                st8(base, output + 80 + ch, 1);
            }
        };
        for (unsigned in = 0; in < 8; ++in) {
            if (in >= ld32(base, packet + 64) || !ld8(base, packet + 80 + in)) continue;
            const uint32_t src = ld32(base, packet + in*4);
            if (!src) continue;
            for (unsigned ch = 0; ch < 8; ++ch)
                mix(src, ch, voice + 4 + (in*8 + ch)*4, false);
        }
        if (ld32(base, packet + 64) && ld8(base, packet + 80) && ld32(base, packet)) {
            for (unsigned ch = 8; ch < 16; ++ch) {
                const uint32_t current = voice + 260 + (ch-8)*4;
                ctx.fpscr.disableFlushMode();
                ctx.f1.f64 = ldf(base, current);
                ctx.f2.f64 = ldf(base, current + 288);
                if (!(ctx.f1.f64 < high && ctx.f2.f64 < high))
                    mix(ld32(base, packet), ch, current, true);
            }
        }
    }
    for (uint32_t ch = 0; ch < ld32(base, packet + 64); ++ch)
        st32(base, packet + ch*4, 0);
}
NIER_VERIFY_SPEC(sub_824F4520, 0x824F4520, "fixture=voice_matrix callargs=2 nan=payload");
