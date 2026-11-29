#include "hierarchy_search.h"
using namespace nier::hierarchy;
DECLARE_REX_FUNC(sub_82117910);
DECLARE_REX_FUNC(sub_82117C10);
DECLARE_REX_FUNC(sub_82117D10);
DECLARE_REX_FUNC(sub_82118090);
DECLARE_REX_FUNC(sub_82118290);
DECLARE_REX_FUNC(sub_82118D70);
DECLARE_REX_FUNC(sub_82119008);
DECLARE_REX_FUNC(sub_82119128);
DECLARE_REX_FUNC(sub_82119288);
DECLARE_REX_FUNC(sub_82119390);
DECLARE_REX_FUNC(sub_82119478);
DECLARE_REX_FUNC(sub_82119630);
DECLARE_REX_FUNC(sub_821197B8);
DECLARE_REX_FUNC(sub_82119A70);
DECLARE_REX_FUNC(sub_82119CF0);
DECLARE_REX_FUNC(sub_8211A1F0);
DECLARE_REX_FUNC(sub_8211AB00);
DECLARE_REX_FUNC(sub_8211AF90);
DECLARE_REX_FUNC(sub_82173840);
DECLARE_REX_FUNC(sub_82173AD8);
DECLARE_REX_FUNC(sub_82173BF8);
DECLARE_REX_FUNC(sub_82173D00);
DECLARE_REX_FUNC(sub_82173DE8);
DECLARE_REX_FUNC(sub_82174620);
DECLARE_REX_FUNC(sub_82174860);
DECLARE_REX_FUNC(sub_821751C8);
DECLARE_REX_FUNC(sub_82175A00);
DECLARE_REX_FUNC(sub_821772A0);
DECLARE_REX_FUNC(sub_821FE848);
DECLARE_REX_FUNC(sub_821FEAC0);
DECLARE_REX_FUNC(sub_821FED68);
DECLARE_REX_FUNC(sub_821FF260);
DECLARE_REX_FUNC(sub_821FF9B0);
DECLARE_REX_FUNC(sub_822001F8);

NIER_DECOMP(sub_821197B8) {
    searchLevel(ctx, base, {2, 2, 10, 2, sub_82119128, sub_82119630, sub_82119478}, false);
}
NIER_VERIFY_SPEC(sub_821197B8, 0x821197B8, "fixture=occupancy_level terminal=2");

NIER_DECOMP(sub_82119CF0) {
    searchLevel(ctx, base, {4, 22, 8, 8, sub_82119128, sub_82119A70, sub_82119288}, false);
}
NIER_VERIFY_SPEC(sub_82119CF0, 0x82119CF0, "fixture=occupancy_level terminal=4");

NIER_DECOMP(sub_82200628) {
    searchLevel(ctx, base, {7, 240, 3, 64, sub_82118090, sub_822001F8, sub_821FE848}, false);
}
NIER_VERIFY_SPEC(sub_82200628, 0x82200628, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_821FFDC8) {
    searchLevel(ctx, base, {5, 52, 5, 16, sub_82119128, sub_821FF9B0, sub_821FEAC0}, false);
}
NIER_VERIFY_SPEC(sub_821FFDC8, 0x821FFDC8, "fixture=occupancy_level terminal=5");

NIER_DECOMP(sub_821751C8) {
    searchLevel(ctx, base, {3, 8, 8, 4, sub_82119128, sub_82174860, sub_82173D00}, false);
}
NIER_VERIFY_SPEC(sub_821751C8, 0x821751C8, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_82119A70) {
    searchLevel(ctx, base, {3, 8, 9, 4, sub_82119128, sub_821197B8, sub_82119390}, false);
}
NIER_VERIFY_SPEC(sub_82119A70, 0x82119A70, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_8211A470) {
    searchLevel(ctx, base, {7, 240, 5, 64, sub_82119128, sub_8211A1F0, sub_82118D70}, false);
}
NIER_VERIFY_SPEC(sub_8211A470, 0x8211A470, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_82174860) {
    searchLevel(ctx, base, {2, 2, 9, 2, sub_82119128, sub_82174620, sub_82173DE8}, false);
}
NIER_VERIFY_SPEC(sub_82174860, 0x82174860, "fixture=occupancy_level terminal=2");

NIER_DECOMP(sub_82176848) {
    searchLevel(ctx, base, {5, 52, 6, 16, sub_82119128, sub_82175A00, sub_82173AD8}, false);
}
NIER_VERIFY_SPEC(sub_82176848, 0x82176848, "fixture=occupancy_level terminal=5");

NIER_DECOMP(sub_8211AF90) {
    searchLevel(ctx, base, {10, 2026, 2, 512, sub_82117C10, sub_8211AB00, sub_82118290}, false);
}
NIER_VERIFY_SPEC(sub_8211AF90, 0x8211AF90, "fixture=occupancy_level terminal=10");

NIER_DECOMP(sub_821FF5F8) {
    searchLevel(ctx, base, {3, 8, 7, 4, sub_82119128, sub_821FF260, sub_821FED68}, false);
}
NIER_VERIFY_SPEC(sub_821FF5F8, 0x821FF5F8, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_82175A00) {
    searchLevel(ctx, base, {4, 22, 7, 8, sub_82119128, sub_821751C8, sub_82173BF8}, false);
}
NIER_VERIFY_SPEC(sub_82175A00, 0x82175A00, "fixture=occupancy_level terminal=4");

NIER_DECOMP(sub_82177FA8) {
    searchLevel(ctx, base, {7, 240, 4, 64, sub_82119128, sub_821772A0, sub_82173840}, false);
}
NIER_VERIFY_SPEC(sub_82177FA8, 0x82177FA8, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_8211B2A0) {
    searchLevel(ctx, base, {11, 4072, 1, 1024, sub_82117910, sub_8211AF90, sub_82117D10}, false);
}
NIER_VERIFY_SPEC(sub_8211B2A0, 0x8211B2A0, "fixture=occupancy_level terminal=11");

NIER_DECOMP(sub_82119F70) {
    searchLevel(ctx, base, {5, 52, 7, 16, sub_82119128, sub_82119CF0, sub_82119008}, false);
}
NIER_VERIFY_SPEC(sub_82119F70, 0x82119F70, "fixture=occupancy_level terminal=5");
