#include "../render/cube_radiance.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using nier::render::LimitMissingCubeRadiance;

int main() {
  const std::string source = R"(
{
    vec4 tex = vec4(0.5, 0.5, 0.5, 1.0);
    r[2].w = tex.w;
}
{
    vec4 tex = vec4(0.5, 0.5, 0.5, 1.0);
    r[2].x = tex.x;
    r[2].y = tex.y;
    r[2].z = tex.z;
}
{
    float sa = r[2].w, sb = r[2].w;
    float sr = sa * sb;
    r[3].w = vec4(sr).w;
    vec4 va = r[0];
    vec4 vb = r[1];
    vec4 vc = r[2].xyzz;
    vec4 vr = va * vb + vc;
    r[3].xyz = vr.xyz;
}
{
    vec4 va = r[3].xyzz;
    vec4 vb = PC[0].xyzz;
    vec4 vr = va * vb;
    color0.xyz = vr.xyz;
    color0.w = r[3].w;
}
)";
  auto bounded = source;
  const auto result = LimitMissingCubeRadiance(bounded);
  assert(result.finalGain && result.stubs == 2 && result.rgbStubs == 1 && result.limited == 1);
  auto expected = source;
  const auto rgb = expected.rfind(nier::render::cube_radiance::kStub);
  expected.replace(rgb, nier::render::cube_radiance::kStub.size(),
                   "vec4 tex = vec4(vec3(0.5 / max(1.0, max(PC[0].x, max(PC[0].y, PC[0].z)))), 1.0);");
  assert(bounded == expected);
  assert(LimitMissingCubeRadiance(bounded).limited == 0);

  auto preserveWhen = [&](std::string_view oldText, std::string_view newText) {
    auto variant = source;
    const auto at = variant.find(oldText);
    assert(at != variant.npos);
    variant.replace(at, oldText.size(), newText);
    const auto before = variant;
    assert(LimitMissingCubeRadiance(variant).limited == 0);
    assert(variant == before);
  };
  preserveWhen("vec4 vb = PC[0].xyzz;", "vec4 vb = PC[1].xyzz;");
  preserveWhen("color0.xyz = vr.xyz;", "color0.xyz = va.xyz;");
  preserveWhen("color0.w = r[3].w;", "color0 = vec4(0.0);");
  preserveWhen("vec4 va = r[0];", "vec4 va = nx_sample0(r[2].xy);");
  preserveWhen("float sa = r[2].w, sb = r[2].w;", "float sa = r[2].x, sb = r[2].w;");
  preserveWhen("vec4 va = r[0];", "if (p) {\n    vec4 va = r[0];");
  preserveWhen("r[2].z = tex.z;", "r[2].z = tex.w;");
}
