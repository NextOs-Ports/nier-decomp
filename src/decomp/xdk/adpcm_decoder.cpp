#include <nier/decomp.h>
#include "audio_fast.h"

#include <algorithm>

using namespace nier::guest;
DECLARE_REX_FUNC(sub_82508900);

namespace {
// A product of two binary32 values is exact in binary64. This reproduces the
// guest translation's binary64 multiply-add followed by a binary32 store.
float accumulate(float a, float b, float c) { return float(double(a) * double(b) + double(c)); }

// Most prediction steps accumulate the older sample last. These six steps of
// the unrolled decoder accumulate the newer one last, changing rounding.
constexpr uint32_t newerLast = (1u << 0) | (1u << 2) | (1u << 14) | (1u << 16) | (1u << 21) | (1u << 28);
} // namespace

NIER_DECOMP(sub_8250B078) {
    const uint32_t state = ctx.r3.u32, channels = ld8(base, state);
    if (ctx.r8.u32 != channels) {
        GuestFrame frame(ctx, base, 192);
        ctx.r7.u64 = ctx.r3.u64;
        ctx.r6.u64 = channels;
        ctx.r5.u64 = ctx.r8.u64;
        ctx.r4.s64 = int32_t(0x8208B1E0u);
        ctx.r3.u64 = 0;
        sub_82508900(ctx, base);
        ctx.r3.u64 = 0;
        return;
    }
    const uint32_t limit = std::min(
        {channels ? ctx.r6.u32 / (18 * channels) : 0u, ctx.r10.u32 / 32, uint32_t(ctx.r4.u32 + 31) / 32});
    ctx.fpscr.disableFlushMode();
    const float coeffScale = ldf(base, 0x8208B1DC);
    const float a = int16_t(ld16(base, state + 8)) * coeffScale;
    const float b = int16_t(ld16(base, state + 10)) * coeffScale;
    const float bias = ldf(base, 0x8208B1D8), step = ldf(base, 0x8206A674);
    uint32_t in = ctx.r5.u32, blocks = 0;
    const bool fast = nier::audio_fast::on();
    float residuals[16];
    if (fast)
        for (unsigned k = 0; k < 16; ++k) residuals[k] = ldf(base, 0x8208B198 + 4 * k);
    for (; blocks < limit; ++blocks) {
        for (uint32_t ch = 0; ch < ld8(base, state); ++ch) {
            const uint16_t header = ld16(base, in);
            if (header & 0x8000)
                goto finished;
            const uint16_t seed = ld16(base, state + 2);
            const float scale = float(((header ^ seed) & 0x1fff) + 1) * step;
            st16(base, state + 2, (uint32_t(ld16(base, state + 4)) * seed + ld16(base, state + 6)) & 0x7fff);
            const uint32_t history = state + 44 + 8 * ch;
            float last = ldf(base, history), older = ldf(base, history + 4);
            const uint32_t out = ld32(base, ctx.r9.u32 + 4 * ch) + 128 * blocks;
            if (fast) {
                float scaled[16];
                for (unsigned k = 0; k < 16; ++k) scaled[k] = residuals[k] * scale;
                nier::audio_fast::adpcm(base + out, base + in + 2, scaled, a, b, last, older);
                stf(base, history, last + bias);
                stf(base, history + 4, older + bias);
                in += 18;
                continue;
            }
            for (unsigned word = 0; word < 4; ++word) {
                uint32_t packed = ld32(base, in + 2 + 4 * word);
                for (unsigned nibble = 0; nibble < 8; ++nibble, packed <<= 4) {
                    const unsigned i = word * 8 + nibble;
                    const float residual = ldf(base, 0x8208B198 + (packed >> 28) * 4);
                    const bool reverse = (newerLast >> i) & 1;
                    const float inner = reverse ? older * b : last * a;
                    const float partial = accumulate(residual, scale, inner);
                    const float sample =
                        reverse ? accumulate(last, a, partial) : accumulate(older, b, partial);
                    stf(base, out + 4 * i, sample);
                    older = last;
                    last = sample;
                }
            }
            stf(base, history, last + bias);
            stf(base, history + 4, ldf(base, out + 120) + bias);
            in += 18;
        }
    }
finished:
    st32(base, ctx.r7.u32, blocks * 18 * ld8(base, state));
    ctx.r3.u64 = blocks * 32;
}
NIER_VERIFY_SPEC(sub_8250B078, 0x8250B078, "fixture=adpcm_blocks nan=payload");
