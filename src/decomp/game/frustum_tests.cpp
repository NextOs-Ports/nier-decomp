#include "particle_math.h"
using namespace nier::particle;

NIER_DECOMP(sub_82605748) {
    const uint32_t planes=ctx.r3.u32;
    const Vector sphere=load(base,ctx.r4.u32), center=simde_mm_blend_ps(sphere,simde_mm_set1_ps(1.f),1);
    const float radius=simde_mm_cvtss_f32(sphere);
    ctx.r3.u64=1;
    ctx.fpscr.enableFlushMode();
    for (unsigned i=0;i<6;++i) {
        const float d=simde_mm_cvtss_f32(simde_mm_dp_ps(load(base,planes+16*i),center,0xFF));
        if (-radius>d) { ctx.r3.u64=0; return; }
        if (radius>d && radius>-d) ctx.r3.u64=2;
    }
}
NIER_VERIFY_SPEC(sub_82605748,0x82605748,"fixture=frustum");

NIER_DECOMP(sub_82605800) {
    const uint32_t planes=ctx.r3.u32;
    const Vector lo=load(base,ctx.r4.u32),hi=load(base,ctx.r4.u32+16);
    const Vector constant=load(base,0x820007B0);
    ctx.r3.u64=1;
    for (unsigned i=0;i<6;++i) {
        ctx.fpscr.enableFlushMode();
        const Vector plane=load(base,planes+16*i), normal=zero_w(plane),zero=simde_mm_setzero_ps();
        const Vector pos=simde_mm_cmpgt_ps(normal,zero),neg=simde_mm_cmpgt_ps(zero,normal);
        const Vector far=simde_mm_blend_ps(simde_mm_blendv_ps(lo,hi,simde_mm_shuffle_ps(pos,pos,0xE5)),constant,1);
        const volatile float farDist=simde_mm_cvtss_f32(simde_mm_dp_ps(far,plane,0xFF));
        ctx.fpscr.disableFlushMode();
        const float threshold=ldf(base,0x820454E0);
        if (farDist<threshold) { ctx.r3.u64=0; return; }
        ctx.fpscr.enableFlushMode();
        const Vector near=simde_mm_blend_ps(simde_mm_blendv_ps(lo,hi,simde_mm_shuffle_ps(neg,neg,0xE5)),constant,1);
        const volatile float nearDist=simde_mm_cvtss_f32(simde_mm_dp_ps(near,plane,0xFF));
        ctx.fpscr.disableFlushMode();
        if (nearDist<threshold) ctx.r3.u64=2;
    }
}
NIER_VERIFY_SPEC(sub_82605800,0x82605800,"fixture=frustum");
