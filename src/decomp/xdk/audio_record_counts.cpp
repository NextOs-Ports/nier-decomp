// Signed sample counts accumulated over a chain of audio records.
#include <nier/decomp.h>
using namespace nier::guest;

static uint64_t sumCounts(const uint8_t* base, uint32_t node) {
    uint64_t total = 0;
    while (node) {
        total += int64_t(int32_t(ld32(base, node + 20)));
        node = ld32(base, node);
    }
    return total;
}

NIER_DECOMP(sub_824FBD90) {
    ctx.r3.u64 = sumCounts(base, ld32(base, ctx.r3.u32 + 12));
}
NIER_VERIFY_SPEC(sub_824FBD90, 0x824FBD90, "r3=ptr fixture=count_chain head=12");

NIER_DECOMP(sub_824FBDF0) {
    ctx.r3.u64 = sumCounts(base, ld32(base, ctx.r3.u32 + 24));
}
NIER_VERIFY_SPEC(sub_824FBDF0, 0x824FBDF0, "r3=ptr fixture=count_chain head=24");

NIER_DECOMP(sub_824FBDC0) {
    ctx.r3.u64 = sumCounts(base, ld32(base, ctx.r3.u32 + 16));
}
NIER_VERIFY_SPEC(sub_824FBDC0, 0x824FBDC0, "r3=ptr fixture=count_chain head=16");
