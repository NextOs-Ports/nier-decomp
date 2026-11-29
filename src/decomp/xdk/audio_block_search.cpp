#include <nier/decomp.h>
#include <algorithm>

using namespace nier::guest;

NIER_DECOMP(sub_825079D0) {
    uint32_t node = ld32(base, ctx.r3.u32 + 20);
    const uint32_t requested = ctx.r4.u32;
    const uint32_t alignment = std::max(8u, uint32_t(ctx.r5.u16));
    const bool powerOfTwo = (alignment & (alignment - 1)) == 0;
    do {
        if (!ld8(base, node + 12)) {
            const uint32_t data = node + 28;
            const uint32_t remainder = powerOfTwo ? (data & (alignment - 1)) : data % alignment;
            const uint32_t pad = remainder ? alignment - remainder : 0;
            const uint32_t size = ld32(base, node + 8);
            const uint32_t prefix = ld16(base, node + 14);
            const uint32_t capacity = size + prefix + ld16(base, node + 16);
            const uint8_t kind = ld8(base, node + 13);
            if ((kind == 0 || kind == 2) && int32_t(requested + pad) <= int32_t(capacity)) break;
            if (kind == 2 && size == requested && prefix == pad) break;
        }
        node = ld32(base, node);
    } while (node);
    ctx.r3.u64 = node;
}
NIER_VERIFY_SPEC(sub_825079D0, 0x825079D0, "fixture=audio_free_blocks");

NIER_DECOMP(sub_8250BB90) {
    const uint32_t input = ctx.r3.u32, output = ctx.r5.u32;
    st32(base, output, 0);
    if (ctx.r4.u32 < 16) {
        ctx.r3.s64 = -1;
    } else if (ld16(base, input) != 0x8001) {
        ctx.r3.s64 = -2;
    } else {
        st32(base, output, int16_t(ld16(base, input + 2) + 4));
        ctx.r3.u64 = 0;
    }
}
NIER_VERIFY_SPEC(sub_8250BB90, 0x8250BB90, "r3=bptr r4=range:0..63 r5=bptr fixture=audio_packet_header");

NIER_DECOMP(sub_824F4488) {
    const uint32_t object = ctx.r3.u32;
    const uint32_t count = ld32(base, object + 32);
    const uint32_t keys = ld32(base, object + 40);
    uint32_t slot = 0;
    while (slot < count && ld32(base, keys + slot * 4)) ++slot;
    if (slot == count) {
        ctx.r3.s64 = -1;
        return;
    }
    st32(base, keys + slot * 4, ctx.r4.u32);
    st32(base, ld32(base, object + 44) + slot * 4, ctx.r5.u32);
    ctx.r3.u64 = slot;
}
NIER_VERIFY_SPEC(sub_824F4488, 0x824F4488, "r3=ptr r4=int r5=int fixture=audio_slots");

NIER_DECOMP(sub_825007C0) {
    const uint32_t voice = ctx.r3.u32, cursor = ld32(base, ld32(base, voice + 108) + 84);
    ctx.r3.u64 = 0;
    if (!cursor) return;
    const uint8_t mode = ld8(base, voice + 1824);
    if (mode != 1 && mode != 2) return;
    const uint32_t begin = ld32(base, voice + 1828);
    if (mode == 1) {
        if (begin) {
            const uint32_t quotient = cursor / begin;
            ctx.r3.u64 = uint64_t(cursor) - uint64_t(int64_t(int32_t(quotient)) * int32_t(begin));
        }
        return;
    }
    const uint32_t length = ld32(base, voice + 1832);
    if (cursor <= begin + length) {
        ctx.r3.u64 = cursor;
    } else {
        // divwu by zero returns zero in the reference runtime.
        const uint32_t delta = cursor - begin;
        const uint32_t quotient = length ? delta / length : 0;
        ctx.r3.u64 = uint64_t(cursor) - uint64_t(int64_t(int32_t(quotient)) * int32_t(length));
    }
}
NIER_VERIFY_SPEC(sub_825007C0, 0x825007C0, "r3=ptr fixture=loop_cursor");

NIER_DECOMP(sub_8250A618) {
    const uint32_t object = ctx.r3.u32;
    const uint32_t callback = ld32(base, object + 16);
    if (callback) {
        ctx.r3.u64 = ld32(base, object + 20);
        call_indirect(ctx, base, callback);
    }
}
NIER_VERIFY_SPEC(sub_8250A618, 0x8250A618, "r3=ptr fixture=optional_callback");
