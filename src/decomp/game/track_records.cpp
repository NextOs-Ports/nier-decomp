#include <nier/decomp.h>
using namespace nier::guest;

static void trackValue(PPCContext& ctx, uint8_t* base, unsigned field) {
    const uint32_t track = ctx.r3.u32;
    uint32_t address = 0x820454E0;
    if (ld32(base, track)) {
        const uint32_t index = ld32(base, track + 4);
        if (int32_t(index) >= 0) address = ld32(base, track + 12) + index * 56 + field;
    }
    ctx.fpscr.disableFlushMode();
    ctx.f1.f64 = ldf(base, address);
}

static uint64_t findRecord(uint8_t* base, uint32_t node, uint32_t key, unsigned nextOffset,
                           unsigned valueOffset, uint64_t missing) {
    while (node) {
        if (ld32(base, node) == key) return ld32(base, node + valueOffset);
        node = ld32(base, node + nextOffset);
    }
    return missing;
}

static void assignPair(uint8_t* base, uint32_t destination, uint32_t source) {
    if (source) {
        st32(base, destination, ld32(base, source + 160));
        st32(base, destination + 4, ld32(base, source + 164));
    } else {
        st32(base, destination + 4, 0);
    }
}

NIER_DECOMP(sub_821893A0) {
    trackValue(ctx, base, 8);
}
NIER_VERIFY_SPEC(sub_821893A0, 0x821893A0, "r3=ptr @r3.0=range:0..2 @r3.4=range:0xffffffff..24 @r3.12=ptr");

NIER_DECOMP(sub_821892D0) {
    trackValue(ctx, base, 4);
}
NIER_VERIFY_SPEC(sub_821892D0, 0x821892D0, "r3=ptr @r3.0=range:0..2 @r3.4=range:0xffffffff..24 @r3.12=ptr");

NIER_DECOMP(sub_82189410) {
    trackValue(ctx, base, 20);
}
NIER_VERIFY_SPEC(sub_82189410, 0x82189410, "r3=ptr @r3.0=range:0..2 @r3.4=range:0xffffffff..24 @r3.12=ptr");

NIER_DECOMP(sub_82444A40) {
    ctx.r3.u64 = findRecord(base, ld32(base, ctx.r3.u32 + 8), ctx.r4.u32, 48, 44, 0);
}
NIER_VERIFY_SPEC(sub_82444A40, 0x82444A40, "r3=ptr fixture=key_chain head=8 next=48");

NIER_DECOMP(sub_82325A10) {
    ctx.r3.u64 = findRecord(base, ld32(base, ctx.r3.u32 + 56), ctx.r4.u32, 64, 40, UINT64_MAX);
}
NIER_VERIFY_SPEC(sub_82325A10, 0x82325A10, "r3=ptr fixture=key_chain head=56 next=64");

NIER_DECOMP(sub_82443420) {
    ctx.r3.u64 = findRecord(base, ld32(base, ctx.r3.u32 + 8), ctx.r4.u32, 8, 4, 0);
}
NIER_VERIFY_SPEC(sub_82443420, 0x82443420, "r3=ptr fixture=key_chain head=8 next=8");

NIER_DECOMP(sub_82216450) {
    const int32_t state = int32_t(ld32(base, ctx.r3.u32 + 2520));
    ctx.r3.u64 = state >= 65 && state <= 68;
}
NIER_VERIFY_SPEC(sub_82216450, 0x82216450, "r3=ptr @r3.2520=range:0x3f..70");

NIER_DECOMP(sub_82216478) {
    const int32_t state = int32_t(ld32(base, ctx.r3.u32 + 2520));
    ctx.r3.u64 = state >= 69 && state <= 72;
}
NIER_VERIFY_SPEC(sub_82216478, 0x82216478, "r3=ptr @r3.2520=range:0x43..74");

NIER_DECOMP(sub_822164A0) {
    const int32_t state = int32_t(ld32(base, ctx.r3.u32 + 2520));
    ctx.r3.u64 = state >= 73 && state <= 76;
}
NIER_VERIFY_SPEC(sub_822164A0, 0x822164A0, "r3=ptr @r3.2520=range:0x47..78");

NIER_DECOMP(sub_82214B10) {
    const int32_t state = int32_t(ld32(base, ctx.r3.u32 + 2520));
    ctx.r3.u64 = state >= 0 && state <= 7;
}
NIER_VERIFY_SPEC(sub_82214B10, 0x82214B10, "r3=ptr @r3.2520=range:0xfffffffe..9");

NIER_DECOMP(sub_821C60D0) {
    assignPair(base, ctx.r3.u32 + 2308, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_821C60D0, 0x821C60D0, "r3=ptr r4=ptr fixture=optional_source");

NIER_DECOMP(sub_822113A0) {
    assignPair(base, ctx.r3.u32 + 6704, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_822113A0, 0x822113A0, "r3=ptr r4=ptr fixture=optional_source");

NIER_DECOMP(sub_822113E0) {
    assignPair(base, ctx.r3.u32 + 6896, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_822113E0, 0x822113E0, "r3=ptr r4=ptr fixture=optional_source");

NIER_DECOMP(sub_82218F10) {
    assignPair(base, ctx.r3.u32 + 5364, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_82218F10, 0x82218F10, "r3=ptr r4=ptr fixture=optional_source");

NIER_DECOMP(sub_82317C20) {
    assignPair(base, ctx.r3.u32 + 10612, ctx.r4.u32);
}
NIER_VERIFY_SPEC(sub_82317C20, 0x82317C20, "r3=ptr r4=ptr fixture=optional_source");
