#include <nier/decomp.h>
using namespace nier::guest;
namespace {
void writeNibble(PPCContext& ctx, uint8_t* base, unsigned off, unsigned shift, uint64_t dirty) {
    const uint32_t device = ctx.r3.u32;
    const uint32_t old = ld32(base, device+off);
    st32(base, device+off, (old & ~(15u << shift)) | (ctx.r4.u32 << shift));
    st64(base, device+16, ld64(base,device+16) | dirty);
}
void writeFloatState(PPCContext& ctx, uint8_t* base, unsigned off, unsigned flags, unsigned bit) {
    st32(base, ctx.r1.u32+28, ctx.r4.u32);
    ctx.fpscr.disableFlushMode();
    stf(base, ctx.r3.u32+off, float(double(ldf(base,ctx.r1.u32+28))));
    st64(base,ctx.r3.u32+flags,ld64(base,ctx.r3.u32+flags) | (uint64_t(1)<<bit));
}
void samplerBits(PPCContext& ctx, uint8_t* base, unsigned shift) {
    const uint32_t device = ctx.r3.u32, slot = ctx.r4.u32;
    const uint32_t addr = device+(48+slot)*24;
    st32(base, addr, (ld32(base,addr) & ~(7u<<shift)) | ((ctx.r5.u32 & 7)<<shift));
    const unsigned bit = (slot+32) & 127;
    st64(base, device+24, ld64(base,device+24) | (bit<64 ? (1ull<<63)>>bit : 0));
}
}

NIER_DECOMP(sub_8256B238) {
    writeNibble(ctx, base, 10540, 8, 8192);
}
NIER_VERIFY_SPEC(sub_8256B238, 0x8256B238, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B408) {
    writeNibble(ctx, base, 10544, 24, 4096);
}
NIER_VERIFY_SPEC(sub_8256B408, 0x8256B408, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B210) {
    writeNibble(ctx, base, 10540, 4, 8192);
}
NIER_VERIFY_SPEC(sub_8256B210, 0x8256B210, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B3E0) {
    writeNibble(ctx, base, 10544, 20, 4096);
}
NIER_VERIFY_SPEC(sub_8256B3E0, 0x8256B3E0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B2B0) {
    writeNibble(ctx, base, 10540, 20, 8192);
}
NIER_VERIFY_SPEC(sub_8256B2B0, 0x8256B2B0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B3B8) {
    writeNibble(ctx, base, 10544, 16, 4096);
}
NIER_VERIFY_SPEC(sub_8256B3B8, 0x8256B3B8, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B390) {
    writeNibble(ctx, base, 10544, 12, 4096);
}
NIER_VERIFY_SPEC(sub_8256B390, 0x8256B390, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B340) {
    writeNibble(ctx, base, 10544, 4, 4096);
}
NIER_VERIFY_SPEC(sub_8256B340, 0x8256B340, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B368) {
    writeNibble(ctx, base, 10544, 8, 4096);
}
NIER_VERIFY_SPEC(sub_8256B368, 0x8256B368, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B288) {
    writeNibble(ctx, base, 10540, 16, 8192);
}
NIER_VERIFY_SPEC(sub_8256B288, 0x8256B288, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B2D8) {
    writeNibble(ctx, base, 10540, 24, 8192);
}
NIER_VERIFY_SPEC(sub_8256B2D8, 0x8256B2D8, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B260) {
    writeNibble(ctx, base, 10540, 12, 8192);
}
NIER_VERIFY_SPEC(sub_8256B260, 0x8256B260, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B9C0) {
    writeFloatState(ctx, base, 10692, 32, 34);
}
NIER_VERIFY_SPEC(sub_8256B9C0, 0x8256B9C0, "r3=ptr r4=int nan=payload");

NIER_DECOMP(sub_8256BA18) {
    writeFloatState(ctx, base, 10696, 32, 33);
}
NIER_VERIFY_SPEC(sub_8256BA18, 0x8256BA18, "r3=ptr r4=int nan=payload");

NIER_DECOMP(sub_8256B990) {
    writeFloatState(ctx, base, 10700, 32, 32);
}
NIER_VERIFY_SPEC(sub_8256B990, 0x8256B990, "r3=ptr r4=int nan=payload");

NIER_DECOMP(sub_8256B838) {
    writeFloatState(ctx, base, 10620, 24, 48);
}
NIER_VERIFY_SPEC(sub_8256B838, 0x8256B838, "r3=ptr r4=int nan=payload");

NIER_DECOMP(sub_8256B800) {
    writeFloatState(ctx, base, 10624, 24, 47);
}
NIER_VERIFY_SPEC(sub_8256B800, 0x8256B800, "r3=ptr r4=int nan=payload");

NIER_DECOMP(sub_8256C388) {
    samplerBits(ctx, base, 13);
}
NIER_VERIFY_SPEC(sub_8256C388, 0x8256C388, "r3=ptr r4=range:0..63 r5=int");

NIER_DECOMP(sub_8256C3D8) {
    samplerBits(ctx, base, 16);
}
NIER_VERIFY_SPEC(sub_8256C3D8, 0x8256C3D8, "r3=ptr r4=range:0..63 r5=int");

NIER_DECOMP(sub_8256C338) {
    samplerBits(ctx, base, 10);
}
NIER_VERIFY_SPEC(sub_8256C338, 0x8256C338, "r3=ptr r4=range:0..63 r5=int");
