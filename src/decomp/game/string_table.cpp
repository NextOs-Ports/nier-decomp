// The asset tables contain successive byte strings. At an entry boundary two
// zero bytes end the search. A match returns the address of the first equal entry.
#include <nier/decomp.h>

NIER_DECOMP(sub_823D2B28) {
    const char* needle = reinterpret_cast<const char*>(base + ctx.r4.u32);
    for (;;) {
        const char* entry = reinterpret_cast<const char*>(base + ctx.r3.u32);
        if (!entry[0] && !entry[1]) {
            ctx.r3.u64 = 0;
            return;
        }
        if (entry[0] == needle[0] && std::strcmp(entry, needle) == 0) return;
        ctx.r3.u64 += std::strlen(entry) + 1;
    }
}
NIER_VERIFY_SPEC(sub_823D2B28, 0x823D2B28, "fixture=string_table");

// Search the material-record array by its first word. The count is signed
// and duplicate identifiers select the earliest record.
NIER_DECOMP(sub_823D5770) {
    const int32_t count = int32_t(nier::guest::ld32(base, ctx.r3.u32));
    uint32_t address = ctx.r3.u32 + 4;
    for (int32_t i = 0; i < count; ++i, address += 108) {
        if (nier::guest::ld32(base, address) == ctx.r4.u32) {
            ctx.r3.u64 += uint64_t(i) * 108 + 4;
            return;
        }
    }
    ctx.r3.u64 = 0;
}
NIER_VERIFY_SPEC(sub_823D5770, 0x823D5770, "fixture=material_keys");
