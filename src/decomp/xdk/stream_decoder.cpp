#include <nier/decomp.h>
#include <algorithm>
using namespace nier::guest;
DECLARE_REX_FUNC(sub_8250A1A8); DECLARE_REX_FUNC(sub_8250A0E0);
DECLARE_REX_FUNC(sub_8250A100); DECLARE_REX_FUNC(sub_8250A1C8);
DECLARE_REX_FUNC(sub_8250BBF8); DECLARE_REX_FUNC(sub_8250BB90);
DECLARE_REX_FUNC(sub_8250B590); DECLARE_REX_FUNC(sub_8250B5A0);
DECLARE_REX_FUNC(sub_8250B618); DECLARE_REX_FUNC(sub_8250B5A8);
DECLARE_REX_FUNC(sub_8250B078); DECLARE_REX_FUNC(sub_8250A058);
DECLARE_REX_FUNC(sub_8250A190);

NIER_DECOMP(sub_8250B748) {
    const uint32_t input=ctx.r3.u32;
    if (ctx.r4.u32<16) { ctx.r3.s64=-1; return; }
    if (ld16(base,input)!=0x8000) { ctx.r3.s64=-2; return; }
    const uint32_t sampleCountOut=ld32(base,ctx.r1.u32+84);
    st16(base,ctx.r5.u32,ld16(base,input+2)+4);
    st8(base,ctx.r6.u32,ld8(base,input+4));
    st8(base,ctx.r8.u32,ld8(base,input+5));
    st8(base,ctx.r7.u32,ld8(base,input+6));
    st8(base,ctx.r9.u32,ld8(base,input+7));
    st32(base,ctx.r10.u32,ld32(base,input+8));
    st32(base,sampleCountOut,ld32(base,input+12));
    const int bits=int8_t(ld8(base,ctx.r7.u32));
    const int bytes=int8_t(ld8(base,ctx.r8.u32));
    st32(base,ld32(base,ctx.r1.u32+92),bits ? ((bytes-2)*8)/bits : 0);
    ctx.r3.u64=0;
}
NIER_VERIFY_SPEC(sub_8250B748,0x8250B748,"fixture=adx_fields");

NIER_DECOMP(sub_8250B858) {
    const uint32_t input=ctx.r3.u32, first=ctx.r5.u32, second=ctx.r6.u32;
    if (ctx.r4.u32<20) { ctx.r3.s64=-1; return; }
    if (ld16(base,input)!=0x8000) { ctx.r3.s64=-2; return; }
    const int header=int16_t(ld16(base,input+2));
    if (header<16) { ctx.r3.s64=-1; return; }
    if (ld8(base,input+18)<4) {
        st16(base,second+2,0); st16(base,first+2,0);
        st16(base,second,0); st16(base,first,0);
    } else {
        if (header<28) { ctx.r3.s64=-1; return; }
        for (unsigned ch=0;ch<2;++ch) {
            st16(base,first+ch*2,ld16(base,input+24+4*ch));
            st16(base,second+ch*2,ld16(base,input+26+4*ch));
        }
        const uint32_t channels=uint32_t(int32_t(int8_t(ld8(base,input+7))));
        for (uint32_t ch=2;ch<channels;++ch) {
            st16(base,first+ch*2,ld16(base,input+24+ch*4));
            st16(base,second+ch*2,ld16(base,input+26+ch*4));
        }
    }
    ctx.r3.u64=0;
}
NIER_VERIFY_SPEC(sub_8250B858,0x8250B858,"fixture=adx_fields");

namespace {
void reserve(PPCContext& c,uint8_t* b,uint32_t ring,uint32_t span,bool reading) {
    c.r3.u64=ring; c.r4.u64=span;
    if (reading) sub_8250A1A8(c,b); else sub_8250A0E0(c,b);
}
void commitSpan(PPCContext& c,uint8_t* b,uint32_t ring,uint32_t span,uint32_t bytes,bool reading) {
    c.r3.u64=ring; c.r4.u64=span; c.r5.u64=bytes;
    if (reading) sub_8250A1C8(c,b); else sub_8250A100(c,b);
}
uint32_t packetHeader(PPCContext& c,uint8_t* b,uint32_t ring,uint32_t span,uint32_t length) {
    reserve(c,b,ring,span,true);
    c.r3.u64=ld32(b,span); c.r4.u64=ld32(b,span+4); c.r5.u64=length;
    sub_8250BB90(c,b);
    return ld32(b,length);
}
void releaseSpan(PPCContext& c,uint8_t* b,uint32_t ring,uint32_t span) {
    c.r3.u64=ring; c.r4.u64=1; c.r5.u64=span;
    sub_8250A058(c,b);
}
void startDecoder(PPCContext& c,uint8_t* b,uint32_t voice) {
    const uint32_t samples=ld32(b,voice+204);
    st32(b,voice+48,samples);
    if (const uint32_t notify=ld32(b,voice+72)) {
        c.r3.u64=ld32(b,voice+76); c.r4.u64=samples;
        call_indirect(c,b,notify);
    }
    st32(b,voice+308,1); st32(b,voice+68,0);
    st32(b,voice+44,int8_t(ld8(b,voice+197)));
    c.fpscr.disableFlushMode();
    stf(b,voice+40,float(int32_t(ld32(b,voice+200))));
    c.r3.u64=ld32(b,voice+188); sub_8250B590(c,b);
    c.r3.u64=ld32(b,voice+188); c.r4.s64=int8_t(ld8(b,voice+197)); sub_8250B5A0(c,b);
    c.r3.u64=ld32(b,voice+188); c.r4.s64=int16_t(ld16(b,voice+212)); c.r5.u64=ld32(b,voice+200);
    sub_8250B618(c,b);
    for (uint32_t ch=0; ch<uint32_t(int32_t(int8_t(ld8(b,voice+197)))); ++ch) {
        c.r3.u64=ld32(b,voice+188); c.r4.u64=ch;
        c.r5.u64=ld16(b,voice+214+2*ch); c.r6.u64=ld16(b,voice+230+2*ch);
        sub_8250B5A8(c,b);
    }
}
}

// Drive the packet decoder until the current block is consumed or a channel
// runs out of output space. All reservations are settled through the ring API.
NIER_DECOMP(sub_824FEDC8) {
    const uint32_t voice=ctx.r3.u32;
    GuestFrame frame(ctx,base,288);
    const uint32_t length=frame.slot(80), consumed=frame.slot(84), input=frame.slot(88);
    const uint32_t header=frame.slot(96), pointers=frame.slot(112), outputs=frame.slot(144);
    auto ring=[&] { return ld32(base,voice+4); };
    uint64_t produced=0;
    for (;;) {
        if (!ld32(base,voice+60)) st32(base,voice+56,0);
        const uint32_t state=ld32(base,voice+56);
        if (state!=1) {
            if (state==2) {
                reserve(ctx,base,ring(),header,true);
                if (ld32(base,header+4)>18) st32(base,voice+56,1);
                releaseSpan(ctx,base,ring(),header);
            }
            break;
        }
        if (!ld32(base,voice+308)) {
            reserve(ctx,base,ring(),header,true);
            ctx.r3.u64=ld32(base,header); ctx.r4.u64=ld32(base,header+4); ctx.r5.u64=voice+192;
            sub_8250BBF8(ctx,base);
            const uint32_t bytes=ctx.r3.u32;
            if (bytes) startDecoder(ctx,base,voice);
            commitSpan(ctx,base,ring(),header,bytes,true);
        }
        if (ld32(base,voice+308)==1) {
            st32(base,consumed,0);
            uint32_t bytes=packetHeader(ctx,base,ring(),input,length);
            if (bytes) {
                commitSpan(ctx,base,ring(),input,bytes,true); st32(base,voice+308,0);
                continue;
            }
            uint32_t capacity=0;
            for (uint32_t ch=0; ch<ld32(base,voice+44); ++ch) {
                const uint32_t out=outputs+ch*8;
                reserve(ctx,base,ld32(base,voice+8+4*ch),out,false);
                if (!ld32(base,out) || !ld32(base,out+4)) {
                    commitSpan(ctx,base,ring(),input,0,true); ctx.r3.u64=produced; return;
                }
                st32(base,pointers+4*ch,ld32(base,out));
                capacity=ld32(base,out+4)/4;
            }
            const uint32_t remaining=ld32(base,voice+48)-ld32(base,voice+68);
            ctx.r3.u64=ld32(base,voice+188); ctx.r4.u64=remaining; ctx.r5.u64=ld32(base,input);
            ctx.r6.u64=ld32(base,input+4); ctx.r7.u64=consumed; ctx.r8.u64=ld32(base,voice+44);
            ctx.r9.u64=pointers; ctx.r10.u64=capacity;
            sub_8250B078(ctx,base);
            const uint32_t samples=std::min(ctx.r3.u32,remaining);
            produced+=samples; st32(base,voice+68,ld32(base,voice+68)+samples);
            commitSpan(ctx,base,ring(),input,ld32(base,consumed),true);
            for (uint32_t ch=0; ch<ld32(base,voice+44); ++ch)
                commitSpan(ctx,base,ld32(base,voice+8+4*ch),outputs+ch*8,samples*4,false);
            bytes=packetHeader(ctx,base,ring(),input,length);
            if (bytes) {
                commitSpan(ctx,base,ring(),input,bytes,true); st32(base,voice+308,0);
                continue;
            }
            releaseSpan(ctx,base,ring(),input);
            if (int32_t(ld32(base,voice+48)-ld32(base,voice+68))<=0) {
                reserve(ctx,base,ring(),input,true);
                if (ld32(base,input+4)<=18) st32(base,voice+56,2);
                releaseSpan(ctx,base,ring(),input);
            }
        }
        if (ld8(base,voice+65)==1) {
            ctx.r3.u64=ring(); sub_8250A190(ctx,base);
            if (!ctx.r3.u32) st32(base,voice+56,2);
        }
        break;
    }
    ctx.r3.u64=produced;
}
NIER_VERIFY_SPEC(sub_824FEDC8,0x824FEDC8,"fixture=stream_pump callargs=2 nan=payload");
