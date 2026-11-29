#include "priority_factory.h"
using namespace nier::factory;
DECLARE_REX_FUNC(sub_822D1130);

namespace {
// Stop the running object before replacing it. A callback can change the
// owner's slot, so read it again before destruction and before assignment.
void replaceActive(PPCContext& ctx,uint8_t* base,uint32_t vtable) {
    const uint32_t owner=ctx.r3.u32;
    GuestFrame frame(ctx,base,128);
    ctx.r3.u64=ld32(base,owner+36);
    if (ctx.r3.u32) call_virtual(ctx,base,ctx.r3.u32,2);
    dispose(ctx,base,ld32(base,owner+36));
    st32(base,owner+36,0);
    const uint64_t object=allocate(ctx,base,frame.slot(80),28);
    if (uint32_t(object)) {
        ctx.r3.u64=object; ctx.r4.u64=0;
        sub_822D1130(ctx,base);
        st32(base,uint32_t(object),vtable);
    }
    const uint32_t previous=ld32(base,owner+36);
    if (uint32_t(object)!=previous) dispose(ctx,base,previous);
    st32(base,owner+36,uint32_t(object));
    st8(base,owner+40,0);
    if (!uint32_t(object)) st8(base,owner+41,1);
    ctx.r3.u64=uint32_t(object) ? object : uint64_t(int64_t(int32_t(heap+2088)));
}
}

NIER_DECOMP(sub_8231F688) { replaceActive(ctx,base,0x82038E04); }
NIER_VERIFY_SPEC(sub_8231F688,0x8231F688,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8230F798) { replaceActive(ctx,base,0x82036A1C); }
NIER_VERIFY_SPEC(sub_8230F798,0x8230F798,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82286C38) { replaceActive(ctx,base,0x8202A85C); }
NIER_VERIFY_SPEC(sub_82286C38,0x82286C38,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822D84F8) { replaceActive(ctx,base,0x82032618); }
NIER_VERIFY_SPEC(sub_822D84F8,0x822D84F8,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82317498) { replaceActive(ctx,base,0x820376E4); }
NIER_VERIFY_SPEC(sub_82317498,0x82317498,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822A5190) { replaceActive(ctx,base,0x8202D4C0); }
NIER_VERIFY_SPEC(sub_822A5190,0x822A5190,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8229AF90) { replaceActive(ctx,base,0x8202C2A0); }
NIER_VERIFY_SPEC(sub_8229AF90,0x8229AF90,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82300F28) { replaceActive(ctx,base,0x8203562C); }
NIER_VERIFY_SPEC(sub_82300F28,0x82300F28,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_823152E0) { replaceActive(ctx,base,0x82037194); }
NIER_VERIFY_SPEC(sub_823152E0,0x823152E0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8226EB60) { replaceActive(ctx,base,0x820286D8); }
NIER_VERIFY_SPEC(sub_8226EB60,0x8226EB60,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82292F30) { replaceActive(ctx,base,0x8202B608); }
NIER_VERIFY_SPEC(sub_82292F30,0x82292F30,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8229D208) { replaceActive(ctx,base,0x8202C7D0); }
NIER_VERIFY_SPEC(sub_8229D208,0x8229D208,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8230A068) { replaceActive(ctx,base,0x82035E50); }
NIER_VERIFY_SPEC(sub_8230A068,0x8230A068,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82319DF0) { replaceActive(ctx,base,0x820381DC); }
NIER_VERIFY_SPEC(sub_82319DF0,0x82319DF0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822BA7D8) { replaceActive(ctx,base,0x8202EF18); }
NIER_VERIFY_SPEC(sub_822BA7D8,0x822BA7D8,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822C4950) { replaceActive(ctx,base,0x8202FCC4); }
NIER_VERIFY_SPEC(sub_822C4950,0x822C4950,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822C9B48) { replaceActive(ctx,base,0x82030354); }
NIER_VERIFY_SPEC(sub_822C9B48,0x822C9B48,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822A9CC8) { replaceActive(ctx,base,0x8202DB68); }
NIER_VERIFY_SPEC(sub_822A9CC8,0x822A9CC8,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82276970) { replaceActive(ctx,base,0x820292E4); }
NIER_VERIFY_SPEC(sub_82276970,0x82276970,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82318CD0) { replaceActive(ctx,base,0x82037CB4); }
NIER_VERIFY_SPEC(sub_82318CD0,0x82318CD0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8229FD18) { replaceActive(ctx,base,0x8202CD9C); }
NIER_VERIFY_SPEC(sub_8229FD18,0x8229FD18,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_82272DF0) { replaceActive(ctx,base,0x82028D38); }
NIER_VERIFY_SPEC(sub_82272DF0,0x82272DF0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822B1D90) { replaceActive(ctx,base,0x8202E72C); }
NIER_VERIFY_SPEC(sub_822B1D90,0x822B1D90,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822955E8) { replaceActive(ctx,base,0x8202B700); }
NIER_VERIFY_SPEC(sub_822955E8,0x822955E8,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822BF600) { replaceActive(ctx,base,0x8202F5F4); }
NIER_VERIFY_SPEC(sub_822BF600,0x822BF600,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822CB848) { replaceActive(ctx,base,0x82030450); }
NIER_VERIFY_SPEC(sub_822CB848,0x822CB848,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8231A7D0) { replaceActive(ctx,base,0x820386F4); }
NIER_VERIFY_SPEC(sub_8231A7D0,0x8231A7D0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822E8360) { replaceActive(ctx,base,0x82033A34); }
NIER_VERIFY_SPEC(sub_822E8360,0x822E8360,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822FB8D8) { replaceActive(ctx,base,0x82034F0C); }
NIER_VERIFY_SPEC(sub_822FB8D8,0x822FB8D8,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822AEB68) { replaceActive(ctx,base,0x8202E1D0); }
NIER_VERIFY_SPEC(sub_822AEB68,0x822AEB68,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8227D1E0) { replaceActive(ctx,base,0x82029FB4); }
NIER_VERIFY_SPEC(sub_8227D1E0,0x8227D1E0,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822CEA38) { replaceActive(ctx,base,0x82030968); }
NIER_VERIFY_SPEC(sub_822CEA38,0x822CEA38,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822F2500) { replaceActive(ctx,base,0x82034778); }
NIER_VERIFY_SPEC(sub_822F2500,0x822F2500,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_8228E988) { replaceActive(ctx,base,0x8202AED4); }
NIER_VERIFY_SPEC(sub_8228E988,0x8228E988,"fixture=replacement_factory callargs=2");

NIER_DECOMP(sub_822DF778) { replaceActive(ctx,base,0x82032D24); }
NIER_VERIFY_SPEC(sub_822DF778,0x822DF778,"fixture=replacement_factory callargs=2");
