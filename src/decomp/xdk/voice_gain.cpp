#include <nier/decomp.h>
#include <cmath>
using namespace nier::guest;
DECLARE_REX_FUNC(sub_825089B8);
DECLARE_REX_FUNC(sub_825021B0);
DECLARE_REX_FUNC(sub_825024F0);
DECLARE_REX_FUNC(sub_825029F0);
DECLARE_REX_FUNC(sub_824E0038);
DECLARE_REX_FUNC(sub_824F4520);

NIER_DECOMP(sub_825021B0) {
    const uint32_t dest=ctx.r3.u32, source=ctx.r4.u32;
    GuestFrame frame(ctx,base,112);
    const uint32_t count=ld32(base,source+72);
    ctx.fpscr.disableFlushMode();
    stf(base,dest+76,ldf(base,source+76));
    st32(base,dest+68,0); st32(base,dest+64,8); st32(base,dest+72,count);
    std::memset(base+dest+80,0,16);
    if (ld32(base,source+64)!=8) {
        ctx.r3.u64=0; ctx.r4.s64=int32_t(0x8208A438); ctx.r5.s64=-1;
        sub_825089B8(ctx,base);
    }
    for (uint32_t i=0; i<ld32(base,dest+64); ++i)
        st32(base,dest+4*i,dest+96+516*i);
    ctx.r3.u64=dest;
}
NIER_VERIFY_SPEC(sub_825021B0,0x825021B0,"r3=ptr r4=ptr @r4.64=const:8 @r4.72=range:0..128");

NIER_DECOMP(sub_825024F0) {
    const uint32_t voice=ctx.r3.u32, out=ctx.r4.u32;
    const double volume=ctx.f1.f64;
    GuestFrame frame(ctx,base,8672);
    ctx.fpscr.disableFlushMode();
    const float target=ldf(base,voice+260), previous=ldf(base,voice+264);
    const bool ramp=target!=previous;
    const double gain=ramp ? volume : float(target*volume);
    const bool bypass=!ramp && gain==ldf(base,0x8208A428);
    const bool mute=!ramp && gain==ldf(base,0x8208A42C);
    const uint32_t packet=bypass || mute ? out : frame.slot(ramp ? 128 : 4352);
    if (packet!=out) {
        ctx.r3.u64=packet; ctx.r4.u64=out;
        sub_825021B0(ctx,base);
    }
    ctx.r3.u64=ld32(base,ld32(base,voice+8));
    if (ctx.r3.u32) {
        ctx.r4.u64=packet;
        call_virtual(ctx,base,ctx.r3.u32,0);
    }
    if (bypass) return;
    if (mute) {
        std::memset(base+out+80,0,ld32(base,out+68));
        return;
    }
    ctx.fpscr.disableFlushMode();
    const float from=ramp ? ldf(base,voice+264) : previous;
    const float step=ramp ? float(double(float(ldf(base,voice+260)-from))/float(ld32(base,packet+72))) : 0;
    const uint32_t channels=ld32(base,packet+68);
    st32(base,out+68,channels);
    if (!ramp) ctx.r3.u64=0;
    for (uint32_t ch=0; ch<channels; ++ch) {
        const uint32_t src=ch<16 && ch<ld32(base,packet+64) ? ld32(base,packet+4*ch) : 0;
        const bool valid=ch<16 && ch<ld32(base,out+64);
        const uint32_t dst=valid ? ld32(base,out+4*ch) : 0;
        const uint32_t samples=valid ? ld32(base,out+72) : 0;
        if (ramp) ctx.r3.u64=src;
        const bool active=ld8(base,packet+80+ch)==1 && src && dst;
        if (active) {
            for (uint32_t i=0; i<samples; ++i) {
                const double sample=ldf(base,src+4*i);
                double scale=gain;
                if (ramp) {
                    if ((i&3)==1 && i+2<samples) ctx.f1.f64=sample;
                    const double envelope=float(std::fma(double(float(i)),double(step),double(from)));
                    scale=float(envelope*volume);
                }
                stf(base,dst+4*i,float(sample*scale));
            }
        }
        st8(base,out+80+ch,active);
        if (!ramp) ctx.r3.u64=ch+1;
    }
    if (ramp) st32(base,voice+264,ld32(base,voice+260));
    for (uint32_t ch=0; ch<ld32(base,packet+64); ++ch) st32(base,packet+ch*4,0);
}
NIER_VERIFY_SPEC(sub_825024F0,0x825024F0,"fixture=voice_gain callargs=2 nan=payload");

NIER_DECOMP(sub_824F4AD8) {
    const uint32_t bus=ctx.r3.u32, packet=ctx.r4.u32;
    GuestFrame frame(ctx,base,128);
    ctx.r3.u64=packet;
    sub_824E0038(ctx,base);
    for (uint32_t slot=0; slot<ld32(base,bus+32); ++slot) {
        const uint32_t voice=ld32(base,ld32(base,bus+40)+4*slot);
        if (!voice) continue;
        ctx.r3.u64=bus; ctx.r4.u64=packet; ctx.r5.u64=voice;
        sub_824F4520(ctx,base);
    }
    st32(base,packet+68,ld32(base,packet+64));
}
NIER_VERIFY_SPEC(sub_824F4AD8,0x824F4AD8,"fixture=voice_bus callargs=2 nan=payload");

NIER_DECOMP(sub_825031E0) {
    const uint32_t voice=ctx.r3.u32, envelope=ld32(base,voice+232);
    GuestFrame frame(ctx,base,128);
    if (!envelope) {
        ctx.fpscr.disableFlushMode();
        ctx.f1.f64=ldf(base,voice+28);
        sub_825024F0(ctx,base);
        return;
    }
    ctx.r5.u64=envelope; ctx.r6.u64=voice+36; ctx.r7.u64=voice+32;
    sub_825029F0(ctx,base);
    const uint32_t index=ld32(base,voice+36);
    ctx.fpscr.disableFlushMode();
    if (index<4 && index<ld32(base,envelope+80)) {
        const uint32_t key=envelope+20*index;
        const float t=float(ld32(base,voice+32));
        st32(base,voice+268,ld32(base,key+16));
        stf(base,voice+28,float(std::fma(double(t),double(ldf(base,key)),double(ldf(base,key+4)))));
    } else {
        st32(base,voice+268,ld32(base,envelope+92)); stf(base,voice+28,ldf(base,envelope+88));
        st32(base,voice+232,0);
    }
}
NIER_VERIFY_SPEC(sub_825031E0,0x825031E0,"fixture=voice_gain callargs=2 nan=payload");

NIER_DECOMP(sub_8250B5A8) {
    const uint32_t state=ctx.r3.u32,ch=ctx.r4.u32;
    st16(base,state+12+4*ch,ctx.r5.u16);
    st16(base,state+14+4*ch,ctx.r6.u16);
    ctx.fpscr.disableFlushMode();
    const float scale=ldf(base,0x8200072C);
    stf(base,state+44+8*ch,float(double(ctx.r5.s16)*scale));
    stf(base,state+48+8*ch,float(double(ctx.r6.s16)*scale));
}
NIER_VERIFY_SPEC(sub_8250B5A8,0x8250B5A8,"r3=ptr r4=range:0..7 r5=int r6=int");
