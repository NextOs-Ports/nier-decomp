#include "particle_math.h"
#include <algorithm>
using namespace nier::particle;
DECLARE_REX_FUNC(sub_8218D330);
DECLARE_REX_FUNC(sub_8218D508);
DECLARE_REX_FUNC(sub_8218D670);

namespace {
constexpr uint32_t poseMatrices=0x84841594;
void composeBone(PPCContext& ctx,uint8_t* base,uint32_t bone,uint32_t flags,uint32_t parent,uint32_t parents) {
    GuestFrame frame(ctx,base,192);
    if (ld8(base,flags+parent)==1) {
        const int16_t grandParent=int16_t(ld16(base,parents+2*parent));
        if (grandParent<0) st8(base,flags+parent,0);
        else composeBone(ctx,base,parent,flags,uint32_t(grandParent),parents);
    }
    const uint32_t matrices=ld32(base,poseMatrices), dest=matrices+64*bone, temp=frame.slot(80);
    composeRows(ctx,base,temp,matrices+64*parent,dest);
    for (unsigned row=0;row<4;++row) store(base,dest+16*row,load(base,temp+16*row));
    st8(base,flags+bone,0);
    ctx.r3.u64=temp;
}
Vector identityComponent(unsigned component) {
    if (component==0) return simde_mm_set_ps(0.f,0.f,0.f,1.f);
    if (component==1) return simde_mm_setzero_ps();
    return simde_mm_set_ps(1.f,1.f,1.f,0.f);
}
}
NIER_DECOMP(sub_82189840) {
    composeBone(ctx,base,ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32);
}
NIER_VERIFY_SPEC(sub_82189840,0x82189840,"fixture=bone_hierarchy nan=payload");

NIER_DECOMP(sub_821898F0) {
    const int32_t count=ctx.r3.s32;
    const uint32_t flags=ctx.r6.u32, parents=ctx.r5.u32;
    GuestFrame frame(ctx,base,128);
    st32(base,poseMatrices,ctx.r4.u32);
    for (int32_t bone=0;bone<count;++bone) {
        if (ld8(base,flags+bone)!=1) continue;
        const int16_t parent=int16_t(ld16(base,parents+2*bone));
        if (parent>=0) composeBone(ctx,base,uint32_t(bone),flags,uint32_t(parent),parents);
    }
}
NIER_VERIFY_SPEC(sub_821898F0,0x821898F0,"fixture=bone_hierarchy nan=payload");

NIER_DECOMP(sub_82189968) {
    const uint32_t player=ctx.r3.u32;
    GuestFrame frame(ctx,base,176);
    uint32_t dest=ctx.r4.u32;
    const uint32_t clip=ld32(base,player+28);
    if (!clip || !dest) { ctx.r3.u64=0; return; }
    const uint32_t skeleton=ld32(base,player+24);
    if (!skeleton) { ctx.r3.u64=0; return; }
    const int32_t bones=int32_t(ld32(base,skeleton+36));
    const int32_t animated=std::min<int32_t>(ld16(base,clip+6),bones);
    uint32_t rest=skeleton+ld32(base,skeleton+64), keys=ld32(base,player+36);
    for (int32_t bone=0;bone<animated;++bone,dest+=48,rest+=48) {
        for (unsigned component=0; component<3; ++component) {
            if (component==2 && !ld8(base,player+52)) break;
            ctx.r3.u64=ld32(base,player+28); ctx.r4.u64=dest+16*component;
            ctx.r5.u64=uint32_t(bone); ctx.r7.u64=keys ? ld16(base,keys+2*component) : 65535;
            ctx.fpscr.disableFlushMode();
            ctx.f1.f64=ldf(base,player+4);
            if (component==0) sub_8218D330(ctx,base);
            else if (component==1) sub_8218D508(ctx,base);
            else sub_8218D670(ctx,base);
            if (keys) st16(base,keys+2*component,ctx.r3.u16);
            if (ctx.r3.u16==65535)
                store(base,dest+16*component,ld8(base,player+53) ? identityComponent(component) : load(base,rest+16*component));
        }
        if (keys) keys+=6;
    }
    for (int32_t bone=animated;bone<bones;++bone,dest+=48,rest+=48) {
        const bool identity=ld8(base,player+53)!=0;
        for (unsigned component=0;component<3;++component)
            store(base,dest+component*16,identity ? identityComponent(component) : load(base,rest+component*16));
    }
    ctx.r3.u64=1;
}
NIER_VERIFY_SPEC(sub_82189968,0x82189968,"fixture=pose_tracks nan=payload");
