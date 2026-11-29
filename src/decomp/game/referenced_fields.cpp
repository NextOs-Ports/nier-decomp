// Optional references in gameplay and runtime records.
#include <nier/decomp.h>
using namespace nier::guest;

NIER_DECOMP(sub_824940D8) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 4300);
    ctx.r3.u64 = child ? ld32(base, child + 4) : 0;
}
NIER_VERIFY_SPEC(sub_824940D8, 0x824940D8, "r3=ptr fixture=optional_child head=4300");

NIER_DECOMP(sub_82207340) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 5980);
    ctx.r3.u64 = child ? ld32(base, child + 36) : 3;
}
NIER_VERIFY_SPEC(sub_82207340, 0x82207340, "r3=ptr fixture=optional_child head=5980");

NIER_DECOMP(sub_826047A8) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 8);
    ctx.r3.u64 = child ? ld32(base, child + 40) : 0;
}
NIER_VERIFY_SPEC(sub_826047A8, 0x826047A8, "r3=ptr fixture=optional_child head=8");

NIER_DECOMP(sub_82189560) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 128);
    ctx.r3.u64 = child ? ld32(base, child + 36) : 0;
}
NIER_VERIFY_SPEC(sub_82189560, 0x82189560, "r3=ptr fixture=optional_child head=128");

NIER_DECOMP(sub_825B6188) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 8);
    ctx.r3.u64 = child ? ld32(base, child + 60) : 0;
}
NIER_VERIFY_SPEC(sub_825B6188, 0x825B6188, "r3=ptr fixture=optional_child head=8");

NIER_DECOMP(sub_823BD9C8) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 616);
    if (child) st32(base, child + 48, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_823BD9C8, 0x823BD9C8, "r3=ptr r4=int fixture=optional_child head=616");

NIER_DECOMP(sub_824FDD90) {
    const uint32_t child = ld32(base, ctx.r3.u32 + 40);
    if (child) st32(base, child + 56, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_824FDD90, 0x824FDD90, "r3=ptr r4=int fixture=optional_child head=40");
