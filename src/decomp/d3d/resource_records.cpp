#include <nier/decomp.h>

using namespace nier::guest;

NIER_DECOMP(sub_8258C360) {
    const uint32_t before = ctx.r4.u32, node = ctx.r5.u32;
    if (before == node) return;
    const uint32_t next = ld32(base, node), previous = ld32(base, node + 4);
    st32(base, previous, next);
    st32(base, next + 4, previous);
    const uint32_t insertAfter = ld32(base, before + 4);
    st32(base, insertAfter, node);
    st32(base, node + 4, insertAfter);
    st32(base, node, before);
    st32(base, before + 4, node);
}
NIER_VERIFY_SPEC(sub_8258C360, 0x8258C360, "fixture=record_list");

NIER_DECOMP(sub_825850B8) {
    const uint32_t format = ctx.r3.u32;
    ctx.r3.u64 = (format >= 30 && format <= 32) || (format >= 36 && format <= 38) ||
                 format == 57 || format == 63;
}
NIER_VERIFY_SPEC(sub_825850B8, 0x825850B8, "r3=range:0..80");

NIER_DECOMP(sub_825FFA68) {
    const uint32_t dest = ctx.r3.u32 + 168 + ctx.r4.u32 * 16;
    st32(base, dest, ctx.r5.u32);
    st32(base, dest + 4, ctx.r6.u32);
    st32(base, dest + 8, ctx.r7.u32);
    st32(base, dest + 12, ctx.r8.u32);
}
NIER_VERIFY_SPEC(sub_825FFA68, 0x825FFA68, "r3=ptr r4=range:0..64 r5=int r6=int r7=int r8=int");

NIER_DECOMP(sub_8256A320) {
    const uint32_t device = ctx.r3.u32;
    st32(base, device + 10568, (ld32(base, device + 10568) & ~7u) | (ctx.r4.u32 & 7));
    st64(base, device + 16, ld64(base, device + 16) | 64);
}
NIER_VERIFY_SPEC(sub_8256A320, 0x8256A320, "r3=ptr r4=int");

NIER_DECOMP(sub_8256A748) {
    const uint32_t device = ctx.r3.u32;
    const uint32_t flags = (ld32(base, device + 12028) & ~0x40000000u) | ((ctx.r4.u32 & 1) << 30);
    st32(base, device + 12028, flags);
    uint32_t packed = ld32(base, device + 12024);
    if (!(flags & 0x80000000u)) {
        packed = 0x10001;
    } else if (!ctx.r4.u32) {
        const uint32_t fields = (packed & 0x1010u) | rlwinm(packed, 4, 12, 27);
        packed = (packed & 0xffff) | (rlwinm(fields, 12, 0, 15) & ~0x10100000u);
    }
    st32(base, device + 10552, packed);
    st32(base, device + 10584, packed);
    st32(base, device + 10588, packed);
    st32(base, device + 10592, packed);
    st64(base, device + 16, ld64(base, device + 16) | 0x407);
}
NIER_VERIFY_SPEC(sub_8256A748, 0x8256A748, "r3=ptr r4=range:0..3 @r3.12028=int @r3.12024=int");

NIER_DECOMP(sub_825B40F8) {
    const uint32_t queue = ctx.r3.u32;
    ctx.r3.u64 = 0;
    if (ld32(base, queue + 20)) return;
    const uint32_t dest = ld32(base, queue + 16);
    if (!dest) return;
    const int64_t used = int64_t(int32_t(dest)) - int32_t(ld32(base, queue + 12));
    if (uint64_t(used + 48) > uint64_t(int64_t(int32_t(ld32(base, queue + 4))))) return;
    st32(base, queue + 16, dest + 48);
    st32(base, queue + 8, ld32(base, queue + 8) + 1);
    st32(base, dest + 8, ctx.r6.u32);
    st32(base, dest + 12, ctx.r7.u32);
    st32(base, dest, 0x30010000);
    st32(base, dest + 4, ctx.r5.u32);
    const uint32_t src = ctx.r4.u32 & ~15u;
    std::memmove(base + (dest + 16), base + src, 16);
    // The three element stores align to a word even when dest is unaligned.
    uint8_t xyz[12];
    std::memcpy(xyz, base + (src + 16), sizeof(xyz));
    std::memcpy(base + ((dest + 32) & ~3u), xyz, sizeof(xyz));
    st32(base, dest + 44, ctx.r8.u32);
    ctx.r3.u64 = 1;
}
NIER_VERIFY_SPEC(sub_825B40F8, 0x825B40F8, "r3=ptr r4=bptr fixture=record_queue");

// Detach the bucket sentinels in descending order, preserving the guest's
// repeated reads when the previous and next pointers refer to the sentinel.
NIER_DECOMP(sub_8259CCA0) {
    auto detach = [&](uint32_t entry) {
        const uint32_t next = ld32(base, entry), prev = ld32(base, entry + 4);
        st32(base, prev, next);
        st32(base, next + 4, prev);
    };
    uint32_t entry = ctx.r3.u32 + 32768;
    detach(entry);
    detach(entry);
    for (unsigned i = 0; i < 1024; ++i) {
        entry -= 32;
        detach(entry);
    }
}
NIER_VERIFY_SPEC(sub_8259CCA0, 0x8259CCA0, "r3=ptr fixture=bucket_links");

NIER_DECOMP(sub_825B6440) {
    const uint32_t queue = ctx.r3.u32;
    ctx.r3.u64 = 0;
    if (ld32(base, queue + 20)) return;
    const uint32_t destination = ld32(base, queue + 16);
    if (!destination) return;
    const int64_t used = int64_t(int32_t(destination)) - int32_t(ld32(base, queue + 12));
    if (uint64_t(used + 72) > uint64_t(int64_t(int32_t(ld32(base, queue + 4))))) return;
    st32(base, queue + 16, destination + 72);
    st32(base, queue + 8, ld32(base, queue + 8) + 1);
    st32(base, destination, 0x48020000);
    st32(base, destination + 4, ctx.r4.u32);
    const uint32_t source = ctx.r5.u32 & ~15u;
    for (unsigned row = 0; row < 4; ++row)
        std::memmove(base + (destination + 8 + row*16), base + (source + row*16), 16);
    ctx.r3.u64 = 1;
}
NIER_VERIFY_SPEC(sub_825B6440, 0x825B6440, "r4=int r5=bptr fixture=record_queue");
