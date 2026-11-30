#include "../render/fog_filter.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using nier::render::DisableDistanceFog;
using nier::render::PreserveShaderFog;

int main() {
  const std::string source = R"(
{
    float sa = r[0].x, sb = r[0].y;
    float sr = max(sa, sb);
    r[0].x = vec4(sr).x;
}
{
    vec4 va = (-r[0]).xxxx;
    vec4 vb = vec4(1, 1.44269502, 0, 0).yyyy;
    vec4 vr = va * vb;
    r[0].x = vr.x;
}
{
    float sa = r[0].x, sb = r[0].x;
    float sr = exp2(sa);
    r[0].y = vec4(sr).y;
}
if (!done) {
    {
        float sa = vec4(1, 1.44269502, 0, 0).x, sb = r[0].y;
        float sr = clamp(sa - sb, 0.0, 1.0);
        r[1].x = vec4(sr).x;
    }
    {
        vec4 va = r[1].yzxw;
        vec4 vb = r[1].yzxw;
        vec4 vr = max(va, vb);
        v3.xyzw = vr.xyzw;
    }
}
)";
  auto expected = source;
  const std::string_view opacity = "clamp(sa - sb, 0.0, 1.0)";
  expected.replace(expected.find(opacity), opacity.size(), "0.0");
  auto rewritten = source;
  assert(DisableDistanceFog(rewritten) == 1);
  assert(rewritten == expected);
  assert(DisableDistanceFog(rewritten) == 0);

  auto preserveWhen = [&](std::string_view oldText, std::string_view newText) {
    auto variant = source;
    const auto at = variant.find(oldText);
    assert(at != variant.npos);
    variant.replace(at, oldText.size(), newText);
    const auto before = variant;
    assert(DisableDistanceFog(variant) == 0);
    assert(variant == before);
  };
  preserveWhen("vec4(1, 1.44269502, 0, 0).yyyy", "vec4(1, 1.44269502, 0, 0).xxxx");
  preserveWhen("float sr = max(sa, sb);", "float sr = min(sa, sb);");
  preserveWhen("sb = r[0].y;\n        float sr = clamp", "sb = r[0].x;\n        float sr = clamp");
  preserveWhen("if (!done)", "if (p)");
  preserveWhen("v3.xyzw = vr.xyzw;", "v3.xyw = vr.xyw;");
  preserveWhen("vec4 va = (-r[0]).xxxx;", "vec4 va = (-r[0]).yyyy;");
  assert(PreserveShaderFog(0x42, "deadbeef, 00000042 ,abc"));
  assert(!PreserveShaderFog(0x42, "deadbeef,42garbage,abc"));
}
