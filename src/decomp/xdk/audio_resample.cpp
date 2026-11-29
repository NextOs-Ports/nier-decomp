#include <nier/decomp.h>
#include "audio_fast.h"
#include <cmath>
#include <limits>

using namespace nier::guest;
DECLARE_REX_FUNC(sub_824E0038);

namespace {
uint32_t lowTruncated(float f) {
    if (std::isnan(f) || double(f) <= -0x1p63 || double(f) == 0x1p63)
        return 0;
    if (double(f) > 0x1p63)
        return UINT32_MAX;
    return uint32_t(int64_t(f));
}
uint32_t channelBuffer(const uint8_t *base, uint32_t table, uint32_t ch) {
    return ch < 16 && ch < ld32(base, table + 64) ? ld32(base, table + ch * 4) : 0;
}
} // namespace

// Pull planar samples from the voice and interpolate them into the mix buffer.
// Each channel starts at the same phase, with its own two-sample history.
NIER_DECOMP(sub_824FF5C0) {
    GuestFrame frame(ctx, base, 4480);
    const uint32_t desc = frame.slot(112), voice = ctx.r3.u32, dest = ctx.r4.u32;
    const uint32_t requested = ctx.r6.u32, frames = ctx.r7.u32, offset = ctx.r8.u32;
    ctx.fpscr.disableFlushMode();
    const float step = ldf(base, voice + 28);
    float phase = ldf(base, voice + 32);
    st32(base, desc + 64, 8);
    st32(base, desc + 68, 0);
    st32(base, desc + 72, requested);
    stf(base, desc + 76, float(ctx.f1.f64));
    std::memset(base + desc + 80, 0, 16);
    for (unsigned ch = 0; ch < 8; ++ch)
        st32(base, desc + 4 * ch, frame.slot(208 + ch * 516));
    const uint32_t source = ld32(base, ld32(base, voice + 8));
    if (source) {
        ctx.r3.u64 = source;
        ctx.r4.u64 = desc;
        ctx.r8.u64 = 8;
        call_virtual(ctx, base, source, 0);
    }
    const uint32_t channels = ld32(base, desc + 68);
    if (requested < ld32(base, desc + 72)) {
        ctx.r3.u64 = dest;
        sub_824E0038(ctx, base);
        ctx.r3.u64 = 0;
        return;
    }
    uint32_t produced = 0;
    for (uint32_t ch = 0; ch < channels; ++ch) {
        const uint32_t old = voice + 36 + 4 * ch, recent = voice + 68 + 4 * ch;
        const uint32_t active = dest + 80 + ch, first = voice + 100 + ch;
        if (ld8(base, desc + 80 + ch)) {
            if (offset && !ld8(base, active))
                std::memset(base + channelBuffer(base, dest, ch), 0, uint32_t(offset * 4));
            const uint32_t out = channelBuffer(base, dest, ch) + offset * 4;
            const uint32_t count = ch < 16 && ch < ld32(base, desc + 64) ? ld32(base, desc + 72) : 0;
            uint32_t ptr = channelBuffer(base, desc, ch), consumed = 0;
            phase = ldf(base, voice + 32);
            float prev, next;
            if (ld8(base, first)) {
                prev = 0;
                next = ldf(base, ptr);
                ptr += 4;
                consumed = 1;
                st8(base, first, 0);
            } else {
                prev = ldf(base, old);
                next = ldf(base, recent);
            }
            if (nier::audio_fast::on())
                nier::audio_fast::resample(base + out, base + ptr, count, frames, step, phase, prev, next, consumed);
            else for (uint32_t i = 0; i < frames; ++i) {
                while (!(phase < 1) && consumed < count) {
                    phase -= 1;
                    ++consumed;
                    prev = next;
                    next = ldf(base, ptr);
                    ptr += 4;
                }
                const float a = 1 - phase, b = next * phase;
                stf(base, out + i * 4, float(double(a) * prev + double(b)));
                phase += step;
            }
            stf(base, old, prev);
            stf(base, recent, next);
            st8(base, active, 1);
        } else {
            stf(base, old, 0);
            stf(base, recent, 0);
            st8(base, first, 0);
            if (ld8(base, active) == 1)
                std::memset(base + uint32_t(channelBuffer(base, dest, ch) + 4 * offset), 0,
                            uint32_t(4 * frames));
            const float end = float(double(float(frames - 1)) * step + ldf(base, voice + 32));
            phase = (end - float(lowTruncated(end))) + step;
        }
        produced = frames;
    }
    stf(base, voice + 32, phase);
    st32(base, dest + 68, channels);
    ctx.r3.u64 = produced;
}
NIER_VERIFY_SPEC(sub_824FF5C0, 0x824FF5C0, "fixture=resample_voice nan=payload");
