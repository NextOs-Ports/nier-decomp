#include <nier/decomp.h>
#include <algorithm>

using namespace nier::guest;
DECLARE_REX_FUNC(sub_82508C88);
DECLARE_REX_FUNC(sub_82508CC0);
DECLARE_REX_FUNC(sub_825D3010);

namespace {
void enter(PPCContext &ctx, uint8_t *base, uint32_t ring) {
    ctx.r3.u64 = ld32(base, ring + 8);
    if (ctx.r3.u32)
        sub_82508C88(ctx, base);
}
void leave(PPCContext &ctx, uint8_t *base, uint32_t ring) {
    ctx.r3.u64 = ld32(base, ring + 8);
    if (ctx.r3.u32)
        sub_82508CC0(ctx, base);
}
uint32_t wrap(uint32_t position, uint32_t capacity) {
    // The guest's divwu returns zero for a zero divisor.
    if (position < capacity || !capacity)
        return position;
    return position % capacity;
}
void clearSpan(uint8_t *base, uint32_t span) {
    st32(base, span + 4, 0);
    st32(base, span, 0);
}
void copy(PPCContext &ctx, uint8_t *base, uint32_t dst, uint32_t src, uint32_t size) {
    ctx.r3.u64 = dst;
    ctx.r4.u64 = src;
    ctx.r5.u64 = size;
    sub_825D3010(ctx, base);
}
} // namespace

// Reserve contiguous bytes for writing (0) or reading (1). The ring has a
// mirrored prefix beyond its end, so a reservation may straddle the wrap.
NIER_DECOMP(sub_8250C918) {
    GuestFrame frame(ctx, base, 128);
    const uint32_t ring = ctx.r3.u32, mode = ctx.r4.u32, request = ctx.r5.u32, span = ctx.r6.u32;
    enter(ctx, base, ring);
    if (mode <= 1) {
        const uint32_t cursor = ring + 24 + mode * 4, available = ring + 20 - mode * 4;
        const uint32_t taken = ring + 44 + mode * 8;
        const uint32_t contiguous = ld32(base, ring + 40) - ld32(base, cursor) + ld32(base, ring + 36);
        const uint32_t possible = std::min(ld32(base, available), contiguous);
        st32(base, span + 4, possible);
        const uint32_t n = std::min(possible, request);
        st32(base, span + 4, n);
        st32(base, span, ld32(base, ring + 32) + ld32(base, cursor));
        const uint32_t remaining = ld32(base, available), total = ld32(base, taken);
        st32(base, cursor, wrap(ld32(base, cursor) + n, ld32(base, ring + 36)));
        st32(base, available, remaining - ld32(base, span + 4));
        st32(base, taken, total + ld32(base, span + 4));
    } else
        clearSpan(base, span);
    leave(ctx, base, ring);
}
NIER_VERIFY_SPEC(sub_8250C918, 0x8250C918, "fixture=audio_ring");

// Return a completed span to the other side. On a write-side commit, mirror
// the modified prefix or copy a wrapped suffix back to the start of the ring.
NIER_DECOMP(sub_8250CA88) {
    const uint32_t ring = ctx.r3.u32, mode = ctx.r4.u32, span = ctx.r5.u32;
    uint32_t n = ld32(base, span + 4);
    if (!n || !ld32(base, span))
        return;
    if (mode > 1) {
        clearSpan(base, span);
        return;
    }
    GuestFrame frame(ctx, base, 112);
    if (mode == 1) {
        const uint32_t data = ld32(base, ring + 32), ptr = ld32(base, span), offset = ptr - data;
        const uint32_t mirror = ld32(base, ring + 40);
        if (offset < mirror)
            copy(ctx, base, data + ld32(base, ring + 36) + offset, ptr, std::min(n, mirror - offset));
        n = ld32(base, span + 4);
        const uint32_t start = ld32(base, ring + 32), size = ld32(base, ring + 36);
        const uint32_t end = n - start + ld32(base, span);
        if (end > size) {
            const uint32_t tail = std::min(n, end - size);
            copy(ctx, base, start, start + end - tail, tail);
        }
    }
    enter(ctx, base, ring);
    const uint32_t available = ring + 20 - mode * 4, returned = ring + 48 + mode * 8;
    const uint32_t total = ld32(base, returned);
    st32(base, available, ld32(base, available) + ld32(base, span + 4));
    st32(base, returned, total + ld32(base, span + 4));
    leave(ctx, base, ring);
}
NIER_VERIFY_SPEC(sub_8250CA88, 0x8250CA88, "fixture=audio_ring");

// Undo only the most recent reservation on this side of the ring.
NIER_DECOMP(sub_8250CBE0) {
    const uint32_t ring = ctx.r3.u32, mode = ctx.r4.u32, span = ctx.r5.u32;
    if (!ld32(base, span + 4) || !ld32(base, span))
        return;
    if (mode > 1) {
        clearSpan(base, span);
        return;
    }
    GuestFrame frame(ctx, base, 112);
    enter(ctx, base, ring);
    const uint32_t cursor = ring + 24 + 4 * mode, size = ld32(base, ring + 36);
    const uint32_t prev = wrap(ld32(base, cursor) - ld32(base, span + 4) + size, size);
    if (prev == wrap(ld32(base, span) - ld32(base, ring + 32), size)) {
        const uint32_t available = ring + 20 - mode * 4, taken = ring + 44 + mode * 8;
        st32(base, cursor, prev);
        st32(base, available, ld32(base, available) + ld32(base, span + 4));
        st32(base, taken, ld32(base, taken) - ld32(base, span + 4));
    }
    leave(ctx, base, ring);
}
NIER_VERIFY_SPEC(sub_8250CBE0, 0x8250CBE0, "fixture=audio_ring");

namespace {
// Two span queues share a pool of 16-byte nodes. Each node holds a next
// pointer and a guest address/length pair at +8. Mode 1 permits coalescing.
void insertSpan(PPCContext& ctx, uint8_t* base, bool front) {
    const uint32_t queue = ctx.r3.u32, side = ctx.r4.u32, packet = ctx.r5.u32;
    if (!ld32(base, packet + 4) || !ld32(base, packet)) return;
    GuestFrame frame(ctx, base, 128);
    enter(ctx, base, queue);
    const uint32_t head = queue + 16 + side * 4;
    uint32_t link = head, neighbor = ld32(base, head);
    if (!front && neighbor) {
        while (const uint32_t next = ld32(base, neighbor)) neighbor = next;
        link = neighbor;
    }
    bool joined = false;
    if (neighbor && ld32(base, queue + 12) == 1) {
        const uint32_t start = ld32(base, packet), size = ld32(base, packet + 4);
        const uint32_t oldStart = ld32(base, neighbor + 8), oldSize = ld32(base, neighbor + 12);
        joined = front ? start + size == oldStart : oldStart + oldSize == start;
        if (joined) {
            if (front) st32(base, neighbor + 8, start);
            st32(base, neighbor + 12, ld32(base, neighbor + 12) + ld32(base, packet + 4));
        }
    }
    if (!joined) {
        const uint32_t node = ld32(base, queue + 36);
        if (node) {
            st32(base, queue + 36, ld32(base, node));
            std::memset(base + node, 0, 16);
            st32(base, node + 8, ld32(base, packet));
            st32(base, node + 12, ld32(base, packet + 4));
            if (front) st32(base, node, ld32(base, head));
            st32(base, link, node);
        }
    }
    leave(ctx, base, queue);
}
} // namespace

NIER_DECOMP(sub_8250ACE8) { insertSpan(ctx, base, false); }
NIER_VERIFY_SPEC(sub_8250ACE8, 0x8250ACE8, "fixture=span_queue");
NIER_DECOMP(sub_8250ADE8) { insertSpan(ctx, base, true); }
NIER_VERIFY_SPEC(sub_8250ADE8, 0x8250ADE8, "fixture=span_queue");

NIER_DECOMP(sub_8250AC10) {
    const uint32_t queue = ctx.r3.u32, side = ctx.r4.u32, limit = ctx.r5.u32, output = ctx.r6.u32;
    GuestFrame frame(ctx, base, 144);
    enter(ctx, base, queue);
    const uint32_t head = queue + 16 + side * 4, node = ld32(base, head);
    if (node && ld32(base, node + 12) <= limit) {
        st64(base, output, ld64(base, node + 8));
        st32(base, head, ld32(base, node));
        std::memset(base + node, 0, 16);
        st32(base, node, ld32(base, queue + 36));
        st32(base, queue + 36, node);
    } else if (node && ld32(base, queue + 12) == 1) {
        const uint32_t start = ld32(base, node + 8), size = ld32(base, node + 12);
        st32(base, output, start);
        st32(base, output + 4, limit);
        st32(base, node + 8, start + limit);
        st32(base, node + 12, size - limit);
    } else {
        clearSpan(base, output);
    }
    leave(ctx, base, queue);
}
NIER_VERIFY_SPEC(sub_8250AC10, 0x8250AC10, "fixture=span_queue");

NIER_DECOMP(sub_824FFE88) {
    const uint32_t object = ctx.r3.u32, buffer = ctx.r4.u32;
    if (!ld32(base, object + 36)) {
        GuestFrame frame(ctx, base, 96);
        ctx.r3.u64 = ld32(base, ld32(base, object + 8));
        if (ctx.r3.u32) call_virtual(ctx, base, ctx.r3.u32, 0);
        return;
    }
    const uint32_t advance = ld32(base, buffer + 72);
    st32(base, buffer + 68, 1);
    st8(base, buffer + 80, 0);
    ctx.fpscr.disableFlushMode();
    const float target = ldf(base, object + 28);
    const uint32_t total = ld32(base, object + 32) + advance;
    st32(base, object + 32, total);
    const float time = (float(total) / ldf(base, buffer + 76)) * ldf(base, 0x820007DC);
    if (!(time < target)) st32(base, object + 36, 0);
}
NIER_VERIFY_SPEC(sub_824FFE88, 0x824FFE88, "r3=ptr r4=ptr @r3.36=range:0..1 @r3.8.0=obj");
