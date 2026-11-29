// Move the active chain onto the free list. A pool without a free tail
// delegates to the game's type-specific storage initializer.
#include "pools_template.h"
using namespace nier::guest;

DECLARE_REX_FUNC(sub_821127B8);
DECLARE_REX_FUNC(sub_82116DC0);
DECLARE_REX_FUNC(sub_8211EE78);
DECLARE_REX_FUNC(sub_82146840);
DECLARE_REX_FUNC(sub_821468D8);
DECLARE_REX_FUNC(sub_82146938);
DECLARE_REX_FUNC(sub_82146A38);
DECLARE_REX_FUNC(sub_82146A98);
DECLARE_REX_FUNC(sub_82146AF8);
DECLARE_REX_FUNC(sub_82146B58);
DECLARE_REX_FUNC(sub_821909F0);
DECLARE_REX_FUNC(sub_8219C130);
DECLARE_REX_FUNC(sub_82320BE0);
DECLARE_REX_FUNC(sub_823255E0);
DECLARE_REX_FUNC(sub_82325700);
DECLARE_REX_FUNC(sub_82328FD8);
DECLARE_REX_FUNC(sub_8232A4B0);
DECLARE_REX_FUNC(sub_8232A600);
DECLARE_REX_FUNC(sub_8232A750);
DECLARE_REX_FUNC(sub_82337150);
DECLARE_REX_FUNC(sub_82346890);
DECLARE_REX_FUNC(sub_82358280);
DECLARE_REX_FUNC(sub_823593B0);
DECLARE_REX_FUNC(sub_8237F688);
DECLARE_REX_FUNC(sub_8239B118);
DECLARE_REX_FUNC(sub_8239B210);
DECLARE_REX_FUNC(sub_8239B308);
DECLARE_REX_FUNC(sub_8239B480);
DECLARE_REX_FUNC(sub_823AF2D0);
DECLARE_REX_FUNC(sub_82400980);
DECLARE_REX_FUNC(sub_824372B0);
DECLARE_REX_FUNC(sub_824431D8);
DECLARE_REX_FUNC(sub_824432D0);

static void recycleChain(PPCContext& ctx, uint8_t* base, unsigned firstOffset, unsigned nextOffset, PPCFunc* initialize) {
    const uint32_t fields = ctx.r3.u32 + firstOffset;
    uint32_t node = ld32(base, fields);
    if (!node) return;
    uint32_t tail = ld32(base, fields + 12);
    if (!tail) {
        ctx.r10.u64 = 0;
        ctx.r11.u64 = node;
        initialize(ctx, base);
        return;
    }
    do {
        st32(base, tail + nextOffset, node);
        st32(base, node + nextOffset + 4, ld32(base, fields + 12));
        st32(base, fields + 12, node);
        node = ld32(base, node + nextOffset);
        tail = ld32(base, fields + 12);
    } while (node);
    st32(base, tail + nextOffset, 0);
    st32(base, fields, 0);
    st32(base, fields + 4, 0);
    st32(base, fields + 16, 0);
}

NIER_DECOMP(sub_82111358) {
    recycleChain(ctx, base, 8, 48, sub_82337150);
}
NIER_VERIFY_SPEC(sub_82111358, 0x82111358, "r3=ptr fixture=recycle_chain first=8 next=48");

NIER_DECOMP(sub_821128B0) {
    recycleChain(ctx, base, 8, 152, sub_821127B8);
}
NIER_VERIFY_SPEC(sub_821128B0, 0x821128B0, "r3=ptr fixture=recycle_chain first=8 next=152");

NIER_DECOMP(sub_82116EB8) {
    recycleChain(ctx, base, 8, 340, sub_82116DC0);
}
NIER_VERIFY_SPEC(sub_82116EB8, 0x82116EB8, "r3=ptr fixture=recycle_chain first=8 next=340");

NIER_DECOMP(sub_8211EF70) {
    recycleChain(ctx, base, 8, 392, sub_8211EE78);
}
NIER_VERIFY_SPEC(sub_8211EF70, 0x8211EF70, "r3=ptr fixture=recycle_chain first=8 next=392");

NIER_DECOMP(sub_8214D888) {
    recycleChain(ctx, base, 28416, 1760, sub_82146A38);
}
NIER_VERIFY_SPEC(sub_8214D888, 0x8214D888, "r3=ptr fixture=recycle_chain first=28416 next=1760");

NIER_DECOMP(sub_821525B0) {
    recycleChain(ctx, base, 1440, 144, sub_82146840);
}
NIER_VERIFY_SPEC(sub_821525B0, 0x821525B0, "r3=ptr fixture=recycle_chain first=1440 next=144");

NIER_DECOMP(sub_82153878) {
    recycleChain(ctx, base, 5120, 144, sub_821468D8);
}
NIER_VERIFY_SPEC(sub_82153878, 0x82153878, "r3=ptr fixture=recycle_chain first=5120 next=144");

NIER_DECOMP(sub_82154A18) {
    recycleChain(ctx, base, 20480, 144, sub_82146938);
}
NIER_VERIFY_SPEC(sub_82154A18, 0x82154A18, "r3=ptr fixture=recycle_chain first=20480 next=144");

NIER_DECOMP(sub_821597A8) {
    recycleChain(ctx, base, 3072, 176, sub_82146A98);
}
NIER_VERIFY_SPEC(sub_821597A8, 0x821597A8, "r3=ptr fixture=recycle_chain first=3072 next=176");

NIER_DECOMP(sub_8215A918) {
    recycleChain(ctx, base, 12288, 176, sub_82146AF8);
}
NIER_VERIFY_SPEC(sub_8215A918, 0x8215A918, "r3=ptr fixture=recycle_chain first=12288 next=176");

NIER_DECOMP(sub_8216A2B0) {
    recycleChain(ctx, base, 26496, 3296, sub_82146B58);
}
NIER_VERIFY_SPEC(sub_8216A2B0, 0x8216A2B0, "r3=ptr fixture=recycle_chain first=26496 next=3296");

NIER_DECOMP(sub_821912C0) {
    recycleChain(ctx, base, 8, 208, sub_821909F0);
}
NIER_VERIFY_SPEC(sub_821912C0, 0x821912C0, "r3=ptr fixture=recycle_chain first=8 next=208");

NIER_DECOMP(sub_821A62B0) {
    recycleChain(ctx, base, 8, 32, sub_82325700);
}
NIER_VERIFY_SPEC(sub_821A62B0, 0x821A62B0, "r3=ptr fixture=recycle_chain first=8 next=32");

NIER_DECOMP(sub_82208918) {
    recycleChain(ctx, base, 8, 64, sub_823255E0);
}
NIER_VERIFY_SPEC(sub_82208918, 0x82208918, "r3=ptr fixture=recycle_chain first=8 next=64");

NIER_DECOMP(sub_82217BF0) {
    recycleChain(ctx, base, 8, 112, sub_82328FD8);
}
NIER_VERIFY_SPEC(sub_82217BF0, 0x82217BF0, "r3=ptr fixture=recycle_chain first=8 next=112");

NIER_DECOMP(sub_8225E6A8) {
    recycleChain(ctx, base, 8, 40, sub_8239B480);
}
NIER_VERIFY_SPEC(sub_8225E6A8, 0x8225E6A8, "r3=ptr fixture=recycle_chain first=8 next=40");

NIER_DECOMP(sub_82320CD8) {
    recycleChain(ctx, base, 8, 160, sub_82320BE0);
}
NIER_VERIFY_SPEC(sub_82320CD8, 0x82320CD8, "r3=ptr fixture=recycle_chain first=8 next=160");

NIER_DECOMP(sub_8232A5A8) {
    recycleChain(ctx, base, 8, 136, sub_8232A4B0);
}
NIER_VERIFY_SPEC(sub_8232A5A8, 0x8232A5A8, "r3=ptr fixture=recycle_chain first=8 next=136");

NIER_DECOMP(sub_8232A6F8) {
    recycleChain(ctx, base, 8, 64, sub_8232A600);
}
NIER_VERIFY_SPEC(sub_8232A6F8, 0x8232A6F8, "r3=ptr fixture=recycle_chain first=8 next=64");

NIER_DECOMP(sub_8234C810) {
    recycleChain(ctx, base, 8, 8, sub_8232A750);
}
NIER_VERIFY_SPEC(sub_8234C810, 0x8234C810, "r3=ptr fixture=recycle_chain first=8 next=8");

NIER_DECOMP(sub_82353918) {
    recycleChain(ctx, base, 8, 20, sub_82346890);
}
NIER_VERIFY_SPEC(sub_82353918, 0x82353918, "r3=ptr fixture=recycle_chain first=8 next=20");

NIER_DECOMP(sub_823583A0) {
    recycleChain(ctx, base, 8, 84, sub_82358280);
}
NIER_VERIFY_SPEC(sub_823583A0, 0x823583A0, "r3=ptr fixture=recycle_chain first=8 next=84");

NIER_DECOMP(sub_823594A8) {
    recycleChain(ctx, base, 8, 656, sub_823593B0);
}
NIER_VERIFY_SPEC(sub_823594A8, 0x823594A8, "r3=ptr fixture=recycle_chain first=8 next=656");

NIER_DECOMP(sub_8237F7A8) {
    recycleChain(ctx, base, 8, 68, sub_8237F688);
}
NIER_VERIFY_SPEC(sub_8237F7A8, 0x8237F7A8, "r3=ptr fixture=recycle_chain first=8 next=68");

NIER_DECOMP(sub_8239B428) {
    recycleChain(ctx, base, 8, 36, sub_8239B308);
}
NIER_VERIFY_SPEC(sub_8239B428, 0x8239B428, "r3=ptr fixture=recycle_chain first=8 next=36");

NIER_DECOMP(sub_823A3458) {
    recycleChain(ctx, base, 8, 16, sub_8239B118);
}
NIER_VERIFY_SPEC(sub_823A3458, 0x823A3458, "r3=ptr fixture=recycle_chain first=8 next=16");

NIER_DECOMP(sub_823A34B0) {
    recycleChain(ctx, base, 8, 232, sub_8239B210);
}
NIER_VERIFY_SPEC(sub_823A34B0, 0x823A34B0, "r3=ptr fixture=recycle_chain first=8 next=232");

NIER_DECOMP(sub_823AF3F0) {
    recycleChain(ctx, base, 8, 128, sub_823AF2D0);
}
NIER_VERIFY_SPEC(sub_823AF3F0, 0x823AF3F0, "r3=ptr fixture=recycle_chain first=8 next=128");

NIER_DECOMP(sub_82430470) {
    recycleChain(ctx, base, 8, 12, sub_82400980);
}
NIER_VERIFY_SPEC(sub_82430470, 0x82430470, "r3=ptr fixture=recycle_chain first=8 next=12");

NIER_DECOMP(sub_824373A8) {
    recycleChain(ctx, base, 8, 32, sub_824372B0);
}
NIER_VERIFY_SPEC(sub_824373A8, 0x824373A8, "r3=ptr fixture=recycle_chain first=8 next=32");

NIER_DECOMP(sub_824433C8) {
    recycleChain(ctx, base, 8, 168, sub_824432D0);
}
NIER_VERIFY_SPEC(sub_824433C8, 0x824433C8, "r3=ptr fixture=recycle_chain first=8 next=168");

NIER_DECOMP(sub_82444648) {
    recycleChain(ctx, base, 8, 4, sub_8219C130);
}
NIER_VERIFY_SPEC(sub_82444648, 0x82444648, "r3=ptr fixture=recycle_chain first=8 next=4");

NIER_DECOMP(sub_824446A0) {
    recycleChain(ctx, base, 8, 48, sub_824431D8);
}
NIER_VERIFY_SPEC(sub_824446A0, 0x824446A0, "r3=ptr fixture=recycle_chain first=8 next=48");


NIER_DECOMP(sub_82155CF8) {
    nier::pools::pool_release(base, ctx.r3.u32, ctx.r4.u32, {144, 148, 152},
                              {51200, 51204, 51212, 51216});
}
NIER_VERIFY_SPEC(sub_82155CF8, 0x82155CF8, "fixture=particle_release link=144 tail=51200 free=51212");

NIER_DECOMP(sub_82147790) {
    nier::pools::pool_release(base, ctx.r3.u32, ctx.r4.u32, {944, 948, 952},
                              {491520, 491524, 491532, 491536});
}
NIER_VERIFY_SPEC(sub_82147790, 0x82147790, "fixture=particle_release link=944 tail=491520 free=491532");

NIER_DECOMP(sub_82147BD0) {
    nier::pools::pool_release(base, ctx.r3.u32, ctx.r4.u32, {448, 452, 456},
                              {116000, 116004, 116012, 116016});
}
NIER_VERIFY_SPEC(sub_82147BD0, 0x82147BD0, "fixture=particle_release link=448 tail=116000 free=116012");
