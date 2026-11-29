#pragma once
#include <nier/decomp.h>

DECLARE_REX_FUNC(sub_82149BE0);
DECLARE_REX_FUNC(sub_82296A28);
DECLARE_REX_FUNC(sub_822A1B28);

namespace nier::factory {
using namespace nier::guest;
constexpr uint32_t heap = 0x85AE78A0;

// A pending request has its own descriptor on the guest stack and a concrete
// implementation on the heap. Some constructors install the final vtable
// themselves. Others leave that finalization to the factory.
struct Constructor {
    PPCFunc* fn;
    int arg;                 // -1 means the original does not supply a new r4
    uint32_t vtable;
    unsigned zeroWord;       // optional trailing field
    bool useReturn;
};
inline uint64_t construct(PPCContext& ctx, uint8_t* base, uint64_t object, const Constructor& c) {
    ctx.r3.u64 = object;
    if (c.arg >= 0) ctx.r4.u64 = unsigned(c.arg);
    c.fn(ctx, base);
    if (c.vtable) st32(base, uint32_t(object), c.vtable);
    if (c.zeroWord) st32(base, uint32_t(object) + c.zeroWord, 0);
    return c.useReturn ? ctx.r3.u64 : object;
}

inline void dispose(PPCContext& ctx, uint8_t* base, uint32_t object) {
    if (!object) return;
    ctx.r3.u64 = object;
    ctx.r4.u64 = 1;
    call_virtual(ctx, base, object, 0);
}
inline uint32_t context(PPCContext& ctx, uint8_t* base, uint32_t out) {
    // Initialized singletons need only one load. Delegate cold initialization.
    if (!ld8(base, 0x826908A4)) {
        const uint32_t value = ld32(base, 0x84694CB4);
        st32(base, out, value);
        return value;
    }
    ctx.r3.u64 = out;
    sub_82149BE0(ctx, base);
    return ld32(base, out);
}
inline uint64_t allocate(PPCContext& ctx, uint8_t* base, uint32_t contextSlot, uint32_t size) {
    st32(base, context(ctx, base, contextSlot) + 4, heap);
    ctx.r3.s64 = int32_t(heap);
    ctx.r4.u64 = size;
    call_virtual(ctx, base, heap, 1);
    return ctx.r3.u64;
}

struct Recipe {
    unsigned frame, size;
    Constructor descriptor, queued, active;
    bool destroyDescriptor;
    unsigned clearOffset, clearSize;
};
inline void request(PPCContext& ctx, uint8_t* base, const Recipe& type) {
    const uint32_t owner = ctx.r3.u32;
    GuestFrame frame(ctx, base, type.frame);
    const uint32_t descriptor = frame.slot(96);
    construct(ctx, base, descriptor, type.descriptor);
    if (type.clearSize) std::memset(base + frame.slot(type.clearOffset), 0, type.clearSize);
    const uint32_t active = ld32(base, owner + 20);
    const bool queue = active && int32_t(ld32(base, descriptor + 8)) < int32_t(ld32(base, active + 8));
    if (queue) {
        ctx.r3.u64 = owner + 24;
        ctx.r4.u64 = 0;
        sub_82296A28(ctx, base);
    } else {
        dispose(ctx, base, active);
        st32(base, owner + 20, 0);
    }
    // The queued arm allocates through a helper with its own 112-byte frame.
    uint64_t result;
    if (queue) {
        GuestFrame allocationFrame(ctx, base, 112);
        result = allocate(ctx, base, allocationFrame.slot(80), type.size);
    } else {
        result = allocate(ctx, base, frame.slot(80), type.size);
    }
    if (uint32_t(result)) result = construct(ctx, base, result, queue ? type.queued : type.active);
    if (queue) {
        ctx.r3.u64 = owner + 24;
        ctx.r4.u64 = result;
        sub_82296A28(ctx, base);
    } else {
        const uint32_t previous = ld32(base, owner + 20);
        if (previous != uint32_t(result)) dispose(ctx, base, previous);
        st32(base, owner + 20, uint32_t(result));
    }
    if (!uint32_t(result)) {
        st8(base, owner + 41, 1);
        result = uint64_t(int64_t(int32_t(heap + 2088)));
    }
    if (type.destroyDescriptor) {
        ctx.r3.u64 = descriptor;
        sub_822A1B28(ctx, base);
    } else {
        const uint32_t holder = context(ctx, base, frame.slot(80));
        st32(base, holder + 4, ld32(base, descriptor + 4));
    }
    ctx.r3.u64 = result;
}
} // namespace nier::factory
