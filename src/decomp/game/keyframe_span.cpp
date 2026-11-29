#include "particle_math.h"
using namespace nier::particle;

NIER_DECOMP(sub_82141DB0) {
    const uint32_t position = ctx.r4.u32 + ctx.r5.u32*12;
    auto point = [&](uint32_t address) {
        const auto bytes=simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base+address));
        const auto mask=simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL));
        return zero_w(simde_mm_castsi128_ps(simde_mm_shuffle_epi8(bytes,mask)));
    };
    ctx.fpscr.disableFlushMode();
    const volatile float t=float(ctx.f1.f64);
    const volatile float remaining=float(double(ldf(base,0x820007A4))-ctx.f1.f64);
    ctx.fpscr.enableFlushMode();
    const auto a=zero_w(simde_mm_mul_ps(point(position),simde_mm_set1_ps(remaining)));
    const auto b=zero_w(simde_mm_mul_ps(point(position+12),simde_mm_set1_ps(t)));
    store(base,ctx.r3.u32,simde_mm_add_ps(a,b));
}
NIER_VERIFY_SPEC(sub_82141DB0,0x82141DB0,"r3=bptr r4=bptr r5=range:0..63 f1=f32 nan=payload");

NIER_DECOMP(sub_82188E60) {
    const uint32_t track=ctx.r3.u32;
    ctx.fpscr.disableFlushMode();
    const double start=ldf(base,track+8), end=ldf(base,track+4), time=ctx.f1.f64;
    if (start==end) { ctx.r3.u64=0; return; }
    const bool reverse=ldf(base,track+20)<ldf(base,0x820454E0);
    const bool pastStart=reverse ? !(start<time) : !(start>time);
    const bool beforeEnd=reverse ? time>end : time<end;
    const bool wrapped=ld8(base,track+32) && ld8(base,track+16);
    ctx.r3.u64=wrapped ? (pastStart || beforeEnd) : (pastStart && beforeEnd);
}
NIER_VERIFY_SPEC(sub_82188E60,0x82188E60,"r3=ptr f1=f32");
