#include <nier/decomp.h>
#include <algorithm>

using namespace nier::guest;

// Each descriptor is a guest address followed by a byte count. The first
// output can also be the input. Keep the load/store order for aliased ranges.
static void splitRange(uint8_t* base, uint32_t input, uint32_t limit, uint32_t head, uint32_t tail) {
    st32(base, head, ld32(base, input));
    st32(base, head + 4, ld32(base, input + 4));
    st32(base, tail + 4, ld32(base, head + 4));
    if (ld32(base, head + 4) > limit) st32(base, head + 4, limit);
    const uint32_t left = ld32(base, tail + 4) - ld32(base, head + 4);
    st32(base, tail + 4, left);
    st32(base, tail, left ? ld32(base, head) + ld32(base, head + 4) : 0);
}

NIER_DECOMP(sub_8250A088) {
    splitRange(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}
NIER_VERIFY_SPEC(sub_8250A088, 0x8250A088, "r3=ptr r4=int r5=ptr r6=ptr fixture=range_alias");

static void submitRanges(PPCContext& ctx, uint8_t* base, uint32_t headChannel) {
    const uint64_t self = ctx.r3.u64;
    const uint32_t input = ctx.r4.u32;
    const uint32_t length = std::min(ctx.r5.u32, ld32(base, input + 4));
    GuestFrame frame(ctx, base, 112);
    const uint32_t head = frame.slot(80), tail = frame.slot(88);
    st64(base, head, ld64(base, input));
    splitRange(base, head, length, head, tail);
    ctx.r4.u64 = headChannel;
    ctx.r5.u64 = head;
    ctx.r6.u64 = tail;
    call_virtual(ctx, base, uint32_t(self), 4);
    ctx.r3.u64 = self;
    ctx.r4.u64 = headChannel ^ 1u;
    ctx.r5.u64 = tail;
    call_virtual(ctx, base, uint32_t(self), 3);
}
NIER_DECOMP(sub_8250A100) { submitRanges(ctx, base, 1); }
NIER_VERIFY_SPEC(sub_8250A100, 0x8250A100, "r3=obj r4=ptr r5=int fixture=range_callback");
NIER_DECOMP(sub_8250A1C8) { submitRanges(ctx, base, 0); }
NIER_VERIFY_SPEC(sub_8250A1C8, 0x8250A1C8, "r3=obj r4=ptr r5=int fixture=range_callback");

static void requestRange(PPCContext& ctx, uint8_t* base, uint32_t channel) {
    ctx.r6.u64 = ctx.r4.u64;
    ctx.r4.u64 = channel;
    ctx.r5.s64 = -1;
    call_virtual(ctx, base, ctx.r3.u32, 2);
}
NIER_DECOMP(sub_8250A0E0) { requestRange(ctx, base, 0); }
NIER_VERIFY_SPEC(sub_8250A0E0, 0x8250A0E0, "r3=obj r4=ptr");
NIER_DECOMP(sub_8250A1A8) { requestRange(ctx, base, 1); }
NIER_VERIFY_SPEC(sub_8250A1A8, 0x8250A1A8, "r3=obj r4=ptr");

NIER_DECOMP(sub_824FFF98) {
    const uint32_t object = ctx.r3.u32;
    if (!ld32(base, object + 28)) {
        ctx.r3.u64 = ld32(base, ld32(base, object + 8));
        if (ctx.r3.u32) call_virtual(ctx, base, ctx.r3.u32, 0);
        return;
    }
    const uint32_t output = ctx.r4.u32;
    std::memset(base + (output + 80u), 0, ld32(base, output + 64));
    st32(base, output + 68, 0);
}
NIER_VERIFY_SPEC(sub_824FFF98, 0x824FFF98, "r3=ptr r4=ptr @r3.28=range:0..1 @r3.8.0=obj @r4.64=range:0..2048");

NIER_DECOMP(sub_82500840) {
    const uint32_t flag = ctx.r3.u32 + 1824;
    if (!ld8(base, flag)) st8(base, flag, ctx.r4.u8);
}
NIER_VERIFY_SPEC(sub_82500840, 0x82500840, "r3=ptr r4=u8 @r3.1824=range:0..0x1ffffff");

NIER_DECOMP(sub_825014B8) {
    const uint32_t object = ctx.r3.u32;
    if (ld32(base, object + 16)) (void)ld32(base, object + 1804);
    const uint32_t slot = 461 + ctx.r4.u32 * 8 + ctx.r5.u32;
    ctx.fpscr.disableFlushMode();
    stf(base, object + slot * 4, float(ctx.f1.f64));
}
NIER_VERIFY_SPEC(sub_825014B8, 0x825014B8, "r3=ptr r4=range:0..31 r5=range:0..7 f1=f32");

NIER_DECOMP(sub_824EB428) {
    const uint32_t table = ld32(base, ctx.r3.u32 + 24);
    const uint32_t slot = 27 + ctx.r4.u32 * 8 + ctx.r5.u32;
    ctx.fpscr.disableFlushMode();
    stf(base, table + slot * 4, float(ctx.f1.f64));
}
NIER_VERIFY_SPEC(sub_824EB428, 0x824EB428, "r3=ptr @r3.24=ptr r4=range:0..31 r5=range:0..7 f1=f32");

NIER_DECOMP(sub_824FA338) {
    const uint32_t object = ctx.r3.u32;
    ctx.r3.u64 = (ctx.r4.u32 == UINT32_MAX || ctx.r4.u32 == ld32(base, object + 36)) &&
                 (ctx.r5.u32 == UINT32_MAX || ctx.r5.u32 == ld32(base, object + 40)) &&
                 (ctx.r6.u32 == UINT32_MAX || ctx.r6.u32 == ld32(base, object + 44));
}
NIER_VERIFY_SPEC(sub_824FA338, 0x824FA338, "r3=ptr r4=range:0xffffffff..2 r5=range:0xffffffff..2 r6=range:0xffffffff..2 @r3.36=range:0..2 @r3.40=range:0..2 @r3.44=range:0..2");

NIER_DECOMP(sub_824FBBE8) {
    ctx.fpscr.disableFlushMode();
    ctx.r3.u64 = ldf(base, ctx.r3.u32 + 28) != ldf(base, 0x820454E0u);
}
NIER_VERIFY_SPEC(sub_824FBBE8, 0x824FBBE8, "r3=ptr");

NIER_DECOMP(sub_82500490) {
    const uint32_t object = ctx.r3.u32, packet = ctx.r4.u32;
    GuestFrame frame(ctx, base, 112);
    const uint32_t callback = ld32(base, object + 60);
    if (callback) {
        ctx.r3.u64 = ld32(base, object + 64);
        ctx.r4.u64 = ld32(base, packet + 64);
        ctx.r5.u64 = ld32(base, packet + 72);
        call_indirect(ctx, base, callback);
    }
    ctx.r3.u64 = ld32(base, object + 104);
    ctx.r4.u64 = ld32(base, packet + 72);
    call_virtual(ctx, base, ctx.r3.u32, 1);
}
NIER_VERIFY_SPEC(sub_82500490, 0x82500490, "r3=ptr r4=ptr @r3.104=obj fixture=packet_callback");
