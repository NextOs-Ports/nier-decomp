// Character state queries used by multiple game objects. Keep the allowed
// state values at the individual entry points so the compiler can form a
// range check or a bit test for each set.
#include <nier/decomp.h>
using namespace nier::guest;

template<unsigned... Values>
static bool stateMatches(uint32_t state) {
    return ((state == Values) || ...);
}

NIER_DECOMP(sub_822156E8) {
    ctx.r3.u64 = stateMatches<159, 160, 164, 167>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822156E8, 0x822156E8, "r3=ptr @r3.2520=range:157..169");

NIER_DECOMP(sub_82216C68) {
    ctx.r3.u64 = stateMatches<8, 9, 10>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82216C68, 0x82216C68, "r3=ptr @r3.2520=range:6..12");

NIER_DECOMP(sub_82216C98) {
    ctx.r3.u64 = stateMatches<11, 12, 13, 14, 15, 16>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82216C98, 0x82216C98, "r3=ptr @r3.2520=range:9..18");

NIER_DECOMP(sub_822697C0) {
    ctx.r3.u64 = stateMatches<11, 12, 13, 14, 16, 17>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822697C0, 0x822697C0, "r3=ptr @r3.2520=range:9..19");

NIER_DECOMP(sub_82269820) {
    ctx.r3.u64 = stateMatches<6, 7, 8>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82269820, 0x82269820, "r3=ptr @r3.2520=range:4..10");

NIER_DECOMP(sub_82269850) {
    ctx.r3.u64 = stateMatches<24, 25, 26, 28, 29, 30>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82269850, 0x82269850, "r3=ptr @r3.2520=range:22..32");

NIER_DECOMP(sub_822698C0) {
    ctx.r3.u64 = stateMatches<0, 2, 3, 4>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822698C0, 0x822698C0, "r3=ptr @r3.2520=range:0xfffffffe..6");

NIER_DECOMP(sub_82278190) {
    ctx.r3.u64 = stateMatches<38, 39, 40, 44, 45, 46>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82278190, 0x82278190, "r3=ptr @r3.2520=range:36..48");

NIER_DECOMP(sub_82278460) {
    ctx.r3.u64 = stateMatches<6, 7, 8, 9>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_82278460, 0x82278460, "r3=ptr @r3.2520=range:4..11");

NIER_DECOMP(sub_822784D8) {
    ctx.r3.u64 = stateMatches<32, 33, 34>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822784D8, 0x822784D8, "r3=ptr @r3.2520=range:30..36");

NIER_DECOMP(sub_8228EEC0) {
    ctx.r3.u64 = stateMatches<16, 17, 18, 19, 21, 22>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_8228EEC0, 0x8228EEC0, "r3=ptr @r3.2520=range:14..24");

NIER_DECOMP(sub_8228EF08) {
    ctx.r3.u64 = stateMatches<10, 11, 12, 13, 14, 15>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_8228EF08, 0x8228EF08, "r3=ptr @r3.2520=range:8..17");

NIER_DECOMP(sub_8228F000) {
    ctx.r3.u64 = stateMatches<35, 39, 44, 49>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_8228F000, 0x8228F000, "r3=ptr @r3.2520=range:33..51");

NIER_DECOMP(sub_822BAFE0) {
    ctx.r3.u64 = stateMatches<58, 59, 60>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822BAFE0, 0x822BAFE0, "r3=ptr @r3.2520=range:56..62");

NIER_DECOMP(sub_822E08C0) {
    ctx.r3.u64 = stateMatches<25, 26, 27, 30, 31, 32>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E08C0, 0x822E08C0, "r3=ptr @r3.2520=range:23..34");

NIER_DECOMP(sub_822E1FC8) {
    ctx.r3.u64 = stateMatches<9, 14, 19>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E1FC8, 0x822E1FC8, "r3=ptr @r3.2520=range:7..21");

NIER_DECOMP(sub_822E9788) {
    ctx.r3.u64 = stateMatches<5, 6, 7, 38, 39, 40>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E9788, 0x822E9788, "r3=ptr @r3.2520=range:3..42");

NIER_DECOMP(sub_822E9870) {
    ctx.r3.u64 = stateMatches<24, 28, 32, 36>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E9870, 0x822E9870, "r3=ptr @r3.2520=range:22..38");

NIER_DECOMP(sub_822E9D08) {
    ctx.r3.u64 = stateMatches<0, 1, 18, 30>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E9D08, 0x822E9D08, "r3=ptr @r3.2520=range:0xfffffffe..32");

NIER_DECOMP(sub_822E9E00) {
    ctx.r3.u64 = stateMatches<42, 46, 51, 57>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E9E00, 0x822E9E00, "r3=ptr @r3.2520=range:40..59");

NIER_DECOMP(sub_822E9E38) {
    ctx.r3.u64 = stateMatches<7, 8, 25, 26>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_822E9E38, 0x822E9E38, "r3=ptr @r3.2520=range:5..28");

NIER_DECOMP(sub_8231AAC0) {
    ctx.r3.u64 = stateMatches<1, 2, 3>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_8231AAC0, 0x8231AAC0, "r3=ptr @r3.2520=range:0xfffffffe..5");

NIER_DECOMP(sub_8231AAF0) {
    ctx.r3.u64 = stateMatches<8, 9, 10>(ld32(base, ctx.r3.u32 + 2520));
}
NIER_VERIFY_SPEC(sub_8231AAF0, 0x8231AAF0, "r3=ptr @r3.2520=range:6..12");

NIER_DECOMP(sub_824060B8) {
    ctx.r3.u64 = stateMatches<6, 7, 8>(ld32(base, ctx.r3.u32 + 3552));
}
NIER_VERIFY_SPEC(sub_824060B8, 0x824060B8, "r3=ptr @r3.3552=range:4..10");

NIER_DECOMP(sub_82412BD0) {
    ctx.r3.u64 = stateMatches<1, 2, 3>(ld32(base, ctx.r3.u32 + 8700));
}
NIER_VERIFY_SPEC(sub_82412BD0, 0x82412BD0, "r3=ptr @r3.8700=range:0xfffffffe..5");

NIER_DECOMP(sub_82412EF8) {
    ctx.r3.u64 = stateMatches<5, 6, 7>(ld32(base, ctx.r3.u32 + 8700));
}
NIER_VERIFY_SPEC(sub_82412EF8, 0x82412EF8, "r3=ptr @r3.8700=range:3..9");

NIER_DECOMP(sub_8241CFF0) {
    ctx.r3.u64 = stateMatches<7, 8, 9>(ld32(base, ctx.r3.u32 + 5116));
}
NIER_VERIFY_SPEC(sub_8241CFF0, 0x8241CFF0, "r3=ptr @r3.5116=range:5..11");

NIER_DECOMP(sub_824205B8) {
    ctx.r3.u64 = stateMatches<1, 2, 5>(ld32(base, ctx.r3.u32 + 3552));
}
NIER_VERIFY_SPEC(sub_824205B8, 0x824205B8, "r3=ptr @r3.3552=range:0xfffffffe..7");

NIER_DECOMP(sub_82420740) {
    ctx.r3.u64 = stateMatches<9, 10, 11>(ld32(base, ctx.r3.u32 + 3552));
}
NIER_VERIFY_SPEC(sub_82420740, 0x82420740, "r3=ptr @r3.3552=range:7..13");

NIER_DECOMP(sub_8242C268) {
    ctx.r3.u64 = stateMatches<1, 2, 3>(ld32(base, ctx.r3.u32 + 8));
}
NIER_VERIFY_SPEC(sub_8242C268, 0x8242C268, "r3=ptr @r3.8=range:0xfffffffe..5");
