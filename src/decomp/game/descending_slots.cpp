#include "hierarchy_search.h"
using namespace nier::hierarchy;
DECLARE_REX_FUNC(sub_82117790);
DECLARE_REX_FUNC(sub_82117A08);
DECLARE_REX_FUNC(sub_82117D10);
DECLARE_REX_FUNC(sub_82118190);
DECLARE_REX_FUNC(sub_82118290);
DECLARE_REX_FUNC(sub_82118A90);
DECLARE_REX_FUNC(sub_82118BF8);
DECLARE_REX_FUNC(sub_82118D70);
DECLARE_REX_FUNC(sub_82118EC8);
DECLARE_REX_FUNC(sub_82119008);
DECLARE_REX_FUNC(sub_821191D8);
DECLARE_REX_FUNC(sub_82119288);
DECLARE_REX_FUNC(sub_82119390);
DECLARE_REX_FUNC(sub_82119880);
DECLARE_REX_FUNC(sub_82119B38);
DECLARE_REX_FUNC(sub_82119DB8);
DECLARE_REX_FUNC(sub_8211A038);
DECLARE_REX_FUNC(sub_8211A2B8);
DECLARE_REX_FUNC(sub_8211A538);
DECLARE_REX_FUNC(sub_8211A790);
DECLARE_REX_FUNC(sub_8211ABC8);
DECLARE_REX_FUNC(sub_8211B058);
DECLARE_REX_FUNC(sub_821736F0);
DECLARE_REX_FUNC(sub_82173840);
DECLARE_REX_FUNC(sub_82173998);
DECLARE_REX_FUNC(sub_82173AD8);
DECLARE_REX_FUNC(sub_82173BF8);
DECLARE_REX_FUNC(sub_82173D00);
DECLARE_REX_FUNC(sub_82174928);
DECLARE_REX_FUNC(sub_82175290);
DECLARE_REX_FUNC(sub_82175AC8);
DECLARE_REX_FUNC(sub_82176910);
DECLARE_REX_FUNC(sub_82177368);
DECLARE_REX_FUNC(sub_82178070);
DECLARE_REX_FUNC(sub_821FE6B0);
DECLARE_REX_FUNC(sub_821FE848);
DECLARE_REX_FUNC(sub_821FE980);
DECLARE_REX_FUNC(sub_821FEAC0);
DECLARE_REX_FUNC(sub_821FEC60);
DECLARE_REX_FUNC(sub_821FED68);
DECLARE_REX_FUNC(sub_821FF328);
DECLARE_REX_FUNC(sub_821FF6C0);
DECLARE_REX_FUNC(sub_821FFA78);
DECLARE_REX_FUNC(sub_821FFE90);
DECLARE_REX_FUNC(sub_822002C0);
DECLARE_REX_FUNC(sub_822006F0);
DECLARE_REX_FUNC(sub_82200A80);
DECLARE_REX_FUNC(sub_8233A0F8);

NIER_DECOMP(sub_82175290) {
    searchLevel(ctx, base, {3, 8, 8, 4, sub_821191D8, sub_82174928, sub_82173D00}, true);
}
NIER_VERIFY_SPEC(sub_82175290, 0x82175290, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_8211A538) {
    searchLevel(ctx, base, {7, 240, 5, 64, sub_821191D8, sub_8211A2B8, sub_82118D70}, true);
}
NIER_VERIFY_SPEC(sub_8211A538, 0x8211A538, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_822006F0) {
    searchLevel(ctx, base, {7, 240, 3, 64, sub_82118190, sub_822002C0, sub_821FE848}, true);
}
NIER_VERIFY_SPEC(sub_822006F0, 0x822006F0, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_82119DB8) {
    searchLevel(ctx, base, {4, 22, 8, 8, sub_821191D8, sub_82119B38, sub_82119288}, true);
}
NIER_VERIFY_SPEC(sub_82119DB8, 0x82119DB8, "fixture=occupancy_level terminal=4");

NIER_DECOMP(sub_82177368) {
    searchLevel(ctx, base, {6, 114, 5, 32, sub_821191D8, sub_82176910, sub_82173998}, true);
}
NIER_VERIFY_SPEC(sub_82177368, 0x82177368, "fixture=occupancy_level terminal=6");

NIER_DECOMP(sub_82178070) {
    searchLevel(ctx, base, {7, 240, 4, 64, sub_821191D8, sub_82177368, sub_82173840}, true);
}
NIER_VERIFY_SPEC(sub_82178070, 0x82178070, "fixture=occupancy_level terminal=7");

NIER_DECOMP(sub_8211A790) {
    searchLevel(ctx, base, {8, 494, 4, 128, sub_821191D8, sub_8211A538, sub_82118BF8}, true);
}
NIER_VERIFY_SPEC(sub_8211A790, 0x8211A790, "fixture=occupancy_level terminal=8");

NIER_DECOMP(sub_8211B058) {
    searchLevel(ctx, base, {10, 2026, 2, 512, sub_82117790, sub_8211ABC8, sub_82118290}, true);
}
NIER_VERIFY_SPEC(sub_8211B058, 0x8211B058, "fixture=occupancy_level terminal=10");

NIER_DECOMP(sub_821FFE90) {
    searchLevel(ctx, base, {5, 52, 5, 16, sub_821191D8, sub_821FFA78, sub_821FEAC0}, true);
}
NIER_VERIFY_SPEC(sub_821FFE90, 0x821FFE90, "fixture=occupancy_level terminal=5");

NIER_DECOMP(sub_8211B368) {
    searchLevel(ctx, base, {11, 4072, 1, 1024, sub_82117A08, sub_8211B058, sub_82117D10}, true);
}
NIER_VERIFY_SPEC(sub_8211B368, 0x8211B368, "fixture=occupancy_level terminal=11");

NIER_DECOMP(sub_82119B38) {
    searchLevel(ctx, base, {3, 8, 9, 4, sub_821191D8, sub_82119880, sub_82119390}, true);
}
NIER_VERIFY_SPEC(sub_82119B38, 0x82119B38, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_821FFA78) {
    searchLevel(ctx, base, {4, 22, 6, 8, sub_821191D8, sub_821FF6C0, sub_821FEC60}, true);
}
NIER_VERIFY_SPEC(sub_821FFA78, 0x821FFA78, "fixture=occupancy_level terminal=4");

NIER_DECOMP(sub_82200A80) {
    searchLevel(ctx, base, {8, 494, 2, 128, sub_82117790, sub_822006F0, sub_821FE6B0}, true);
}
NIER_VERIFY_SPEC(sub_82200A80, 0x82200A80, "fixture=occupancy_level terminal=8");

NIER_DECOMP(sub_821784A0) {
    searchLevel(ctx, base, {8, 494, 3, 128, sub_82118190, sub_82178070, sub_821736F0}, true);
}
NIER_VERIFY_SPEC(sub_821784A0, 0x821784A0, "fixture=occupancy_level terminal=8");

NIER_DECOMP(sub_8211ABC8) {
    searchLevel(ctx, base, {9, 1004, 3, 256, sub_82118190, sub_8211A790, sub_82118A90}, true);
}
NIER_VERIFY_SPEC(sub_8211ABC8, 0x8211ABC8, "fixture=occupancy_level terminal=9");

NIER_DECOMP(sub_8211A2B8) {
    searchLevel(ctx, base, {6, 114, 6, 32, sub_821191D8, sub_8211A038, sub_82118EC8}, true);
}
NIER_VERIFY_SPEC(sub_8211A2B8, 0x8211A2B8, "fixture=occupancy_level terminal=6");

NIER_DECOMP(sub_8233AB18) {
    searchLevel(ctx, base, {9, 1004, 1, 256, sub_82117A08, sub_82200A80, sub_8233A0F8}, true);
}
NIER_VERIFY_SPEC(sub_8233AB18, 0x8233AB18, "fixture=occupancy_level terminal=9");

NIER_DECOMP(sub_82175AC8) {
    searchLevel(ctx, base, {4, 22, 7, 8, sub_821191D8, sub_82175290, sub_82173BF8}, true);
}
NIER_VERIFY_SPEC(sub_82175AC8, 0x82175AC8, "fixture=occupancy_level terminal=4");

NIER_DECOMP(sub_8211A038) {
    searchLevel(ctx, base, {5, 52, 7, 16, sub_821191D8, sub_82119DB8, sub_82119008}, true);
}
NIER_VERIFY_SPEC(sub_8211A038, 0x8211A038, "fixture=occupancy_level terminal=5");

NIER_DECOMP(sub_822002C0) {
    searchLevel(ctx, base, {6, 114, 4, 32, sub_821191D8, sub_821FFE90, sub_821FE980}, true);
}
NIER_VERIFY_SPEC(sub_822002C0, 0x822002C0, "fixture=occupancy_level terminal=6");

NIER_DECOMP(sub_821FF6C0) {
    searchLevel(ctx, base, {3, 8, 7, 4, sub_821191D8, sub_821FF328, sub_821FED68}, true);
}
NIER_VERIFY_SPEC(sub_821FF6C0, 0x821FF6C0, "fixture=occupancy_level terminal=3");

NIER_DECOMP(sub_82176910) {
    searchLevel(ctx, base, {5, 52, 6, 16, sub_821191D8, sub_82175AC8, sub_82173AD8}, true);
}
NIER_VERIFY_SPEC(sub_82176910, 0x82176910, "fixture=occupancy_level terminal=5");
