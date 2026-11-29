#include <nier/decomp.h>

#include "audio_fast.h"
#include <cmath>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

using namespace nier::guest;

#if defined(__aarch64__)
namespace {
float32x4_t load_samples(const uint8_t* ptr) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ptr)));
}
void mix_four(uint8_t* dst, const uint8_t* src, float64x2_t gain) {
    const auto in = load_samples(src);
    const auto old = load_samples(dst);
    // The PPC fmadds translation fuses in double, then rounds to float.
    const auto low = vfmaq_f64(vcvt_f64_f32(vget_low_f32(old)),
                               vcvt_f64_f32(vget_low_f32(in)), gain);
    const auto high = vfmaq_f64(vcvt_high_f64_f32(old), vcvt_high_f64_f32(in), gain);
    const auto result = vcvt_high_f32_f64(vcvt_f32_f64(low), high);
    vst1q_u8(dst, vrev32q_u8(vreinterpretq_u8_f32(result)));
}
}
#endif

// Mix a scaled source into a destination in groups of eight big-endian samples.
// The guest rounds the count up to a whole group, including the last store.
NIER_DECOMP(sub_824F3F30) {
    if (!ctx.r5.u32) return;
    ctx.fpscr.disableFlushMode();
    const uint64_t bytes = ((uint64_t(ctx.r5.u32) + 7) / 8) * 32;
    const uint32_t src = ctx.r4.u32, dst = ctx.r3.u32;
    if (nier::audio_fast::on() && (dst <= src || uint64_t(dst) >= uint64_t(src) + bytes) && src + bytes <= (1ull << 32) &&
        dst + bytes <= (1ull << 32)) {
        nier::audio_fast::mix(base + dst, base + src, float(ctx.f1.f64), uint32_t(bytes / 4));
        ctx.r3.u64 = uint64_t(uint32_t(dst + bytes - 4)) + 4;
        ctx.r4.u64 = uint64_t(uint32_t(src + bytes - 4)) + 4;
        return;
    }
#if defined(__aarch64__)
    // For forward overlap the PPC can read a sample just written in this group.
    const bool independent = dst <= src || uint64_t(dst) >= uint64_t(src) + bytes;
    if (independent && src + bytes <= (1ull << 32) && dst + bytes <= (1ull << 32)) {
        const auto gain = vdupq_n_f64(ctx.f1.f64);
        for (uint64_t i = 0; i < bytes; i += 16)
            mix_four(base + dst + i, base + src + i, gain);
    } else
#endif
    {
        for (uint64_t i = 0; i < bytes; i += 4) {
            const float mixed = float(std::fma(double(ldf(base, src + uint32_t(i))), ctx.f1.f64,
                                               double(ldf(base, dst + uint32_t(i)))));
            stf(base, dst + uint32_t(i), mixed);
        }
    }
    ctx.r3.u64 = uint64_t(uint32_t(dst + bytes - 4)) + 4;
    ctx.r4.u64 = uint64_t(uint32_t(src + bytes - 4)) + 4;
}
NIER_VERIFY_SPEC(sub_824F3F30, 0x824F3F30, "r3=ptr r4=ptr r5=range:0..257 f1=f32 nan=payload fixture=mix_alias");
