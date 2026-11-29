// XDK render-state setters. Several entry points update separate bits of the
// same device word. Their pending-state bits are combined before the 64-bit store.
#include <nier/decomp.h>
#include <bit>
using namespace nier::guest;

static void setStateField(PPCContext& ctx, uint8_t* base, uint32_t offset, unsigned rotation,
                          uint32_t mask, uint64_t dirty) {
    const uint32_t device = ctx.r3.u32;
    const uint32_t bits = std::rotl(ctx.r4.u32, int(rotation)) & mask;
    st32(base, device + offset, (ld32(base, device + offset) & ~mask) | bits);
    st64(base, device + 16, ld64(base, device + 16) | dirty);
}

NIER_DECOMP(sub_8256A350) {
    setStateField(ctx, base, 10568, 3, 0x000007F8u, 0x40);
}
NIER_VERIFY_SPEC(sub_8256A350, 0x8256A350, "r3=ptr r4=int");

NIER_DECOMP(sub_8256A380) {
    setStateField(ctx, base, 10556, 3, 0x00000008u, 0x40200);
}
NIER_VERIFY_SPEC(sub_8256A380, 0x8256A380, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AAB8) {
    setStateField(ctx, base, 10548, 4, 0x00000070u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256AAB8, 0x8256AAB8, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AB30) {
    setStateField(ctx, base, 10548, 7, 0x00000080u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256AB30, 0x8256AB30, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AB68) {
    setStateField(ctx, base, 10548, 8, 0x00000700u, 0x800);
}
NIER_VERIFY_SPEC(sub_8256AB68, 0x8256AB68, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AB98) {
    setStateField(ctx, base, 10548, 11, 0x00003800u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256AB98, 0x8256AB98, "r3=ptr r4=int");

NIER_DECOMP(sub_8256ABD0) {
    setStateField(ctx, base, 10548, 17, 0x000E0000u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256ABD0, 0x8256ABD0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AC08) {
    setStateField(ctx, base, 10548, 14, 0x0001C000u, 0x800);
}
NIER_VERIFY_SPEC(sub_8256AC08, 0x8256AC08, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AC68) {
    setStateField(ctx, base, 10548, 23, 0x03800000u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256AC68, 0x8256AC68, "r3=ptr r4=int");

NIER_DECOMP(sub_8256ACA0) {
    setStateField(ctx, base, 10548, 29, 0xE0000000u, 0x20800);
}
NIER_VERIFY_SPEC(sub_8256ACA0, 0x8256ACA0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256ACD8) {
    setStateField(ctx, base, 10548, 26, 0x1C000000u, 0x800);
}
NIER_VERIFY_SPEC(sub_8256ACD8, 0x8256ACD8, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AF98) {
    setStateField(ctx, base, 10568, 15, 0x00008000u, 0x40);
}
NIER_VERIFY_SPEC(sub_8256AF98, 0x8256AF98, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B300) {
    setStateField(ctx, base, 10540, 28, 0xF0000000u, 0x2000);
}
NIER_VERIFY_SPEC(sub_8256B300, 0x8256B300, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B430) {
    setStateField(ctx, base, 10544, 28, 0xF0000000u, 0x1000);
}
NIER_VERIFY_SPEC(sub_8256B430, 0x8256B430, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B8E0) {
    setStateField(ctx, base, 10568, 21, 0x00200000u, 0x40);
}
NIER_VERIFY_SPEC(sub_8256B8E0, 0x8256B8E0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B938) {
    setStateField(ctx, base, 10556, 4, 0x00000010u, 0x200);
}
NIER_VERIFY_SPEC(sub_8256B938, 0x8256B938, "r3=ptr r4=int");

NIER_DECOMP(sub_8256B968) {
    setStateField(ctx, base, 10556, 24, 0xFF000000u, 0x200);
}
NIER_VERIFY_SPEC(sub_8256B968, 0x8256B968, "r3=ptr r4=int");

NIER_DECOMP(sub_8256BAE0) {
    setStateField(ctx, base, 10560, 3, 0x00000008u, 0x100);
}
NIER_VERIFY_SPEC(sub_8256BAE0, 0x8256BAE0, "r3=ptr r4=int");

NIER_DECOMP(sub_8256BB10) {
    setStateField(ctx, base, 10560, 2, 0x00000004u, 0x100);
}
NIER_VERIFY_SPEC(sub_8256BB10, 0x8256BB10, "r3=ptr r4=int");

NIER_DECOMP(sub_8256BB40) {
    setStateField(ctx, base, 10560, 5, 0x00000020u, 0x100);
}
NIER_VERIFY_SPEC(sub_8256BB40, 0x8256BB40, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AA88) {
    setStateField(ctx, base, 10548, 2, 0x00000004u, 0x800);
}
NIER_VERIFY_SPEC(sub_8256AA88, 0x8256AA88, "r3=ptr r4=int");

NIER_DECOMP(sub_8256AC38) {
    setStateField(ctx, base, 10548, 20, 0x00700000u, 0x800);
}
NIER_VERIFY_SPEC(sub_8256AC38, 0x8256AC38, "r3=ptr r4=int");
