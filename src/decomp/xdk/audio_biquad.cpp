#include <nier/decomp.h>
#include "audio_fast.h"

using namespace nier::guest;
namespace {
float multiplyAdd(float a, float b, float c) { return float(double(a) * double(b) + c); }
float subtractProduct(float a, float b, float c) { return float(-(double(a) * double(b) - c)); }
} // namespace

// The effect pulls its input, then filters each active channel in place. Hold
// the two previous inputs and outputs in host registers for the whole block.
NIER_DECOMP(sub_824FFB30) {
    const uint32_t effect = ctx.r3.u32, channels = ctx.r4.u32;
    GuestFrame stack(ctx, base, 112);
    ctx.r3.u64 = ld32(base, ld32(base, effect + 8));
    if (ctx.r3.u32)
        call_virtual(ctx, base, ctx.r3.u32, 0);
    ctx.fpscr.disableFlushMode();
    if (ldf(base, effect + 1216) == 0.f || ldf(base, effect + 1220) == 0.f)
        return;
    const uint32_t count = ld32(base, channels + 68);
    if (!count)
        return;
    ctx.r3.u64 = channels + 80;
    for (uint32_t ch = 0; ch < count; ++ch) {
        if (!ld8(base, channels + 80 + ch) || ch >= 16 || ch >= ld32(base, channels + 64))
            continue;
        const uint32_t n = ld32(base, channels + 72);
        if (!n)
            continue;
        const uint32_t ptr = ld32(base, channels + 4 * ch), section = effect + 112 + 148 * ch;
        const float b0 = ldf(base, section), b1 = ldf(base, section + 4), b2 = ldf(base, section + 8);
        const float a1 = ldf(base, section - 64), a2 = ldf(base, section - 60),
                    gain = ldf(base, section - 76);
        float x1 = ldf(base, section + 36), x2 = ldf(base, section + 40);
        float y1 = ldf(base, section - 32), y2 = ldf(base, section - 28), feed = 0;
        const bool fast = nier::audio_fast::on();
        if (fast)
            feed = nier::audio_fast::biquad(base + ptr, n, b0, b1, b2, a1, a2, gain, x1, x2, y1, y2);
        else for (uint32_t i = 0; i < n; ++i) {
            const float x = ldf(base, ptr + 4 * i);
            feed = multiplyAdd(b1, x1, multiplyAdd(b0, x, b2 * x2));
            const float y = subtractProduct(a1, y1, subtractProduct(a2, y2, feed));
            stf(base, ptr + 4 * i, gain * y);
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
        }
        stf(base, section + 36, x1);
        stf(base, section + 40, x2);
        stf(base, section - 32, y1);
        stf(base, section - 28, y2);
        // The original's four-sample group leaves a2 in f1. A scalar tail
        // instead leaves the feed-forward sum from its last sample.
        ctx.f1.f64 = int32_t(n) >= 4 && (n & 3) == 0 ? a2 : feed;
    }
}
NIER_VERIFY_SPEC(sub_824FFB30, 0x824FFB30, "fixture=biquad_channels nan=payload");
