#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nier::render {
namespace cube_radiance {

constexpr std::string_view kChannels = "xyzw";
constexpr std::string_view kRgb = "xyz";
constexpr std::string_view kStub = "vec4 tex = vec4(0.5, 0.5, 0.5, 1.0);";
constexpr unsigned kRegisterCount = 64;
constexpr unsigned kVa = kRegisterCount, kVb = kVa + 1, kVc = kVa + 2, kVr = kVa + 3;
using Lanes = uint8_t;
using Live = std::array<Lanes, kVr + 1>;

struct Line { std::string_view text; size_t offset; };
struct Operand { unsigned reg; std::string_view lanes; };

inline std::string_view Trim(std::string_view text) {
  const size_t start = text.find_first_not_of(" \t\r");
  return start == text.npos ? std::string_view{} : text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}

inline std::vector<Line> Lines(std::string_view text) {
  std::vector<Line> lines;
  for (size_t start = 0; start < text.size();) {
    const size_t newline = text.find('\n', start);
    const size_t end = newline == text.npos ? text.size() : newline;
    const auto line = Trim(text.substr(start, end - start));
    if (!line.empty() && !line.starts_with("//"))
      lines.push_back({line, size_t(line.data() - text.data())});
    start = end + 1;
  }
  return lines;
}

inline Lanes Mask(std::string_view channels) {
  Lanes mask = 0;
  for (char channel : channels) {
    const size_t lane = kChannels.find(channel);
    if (lane < 4) mask |= Lanes(1u << lane);
  }
  return mask;
}

inline std::optional<Operand> ReadOperand(std::string_view text) {
  const bool negative = text.starts_with("(-r[");
  if (negative) text.remove_prefix(2);
  unsigned reg = 0;
  if (text.starts_with("r[")) {
    text.remove_prefix(2);
    const auto* end = text.data() + text.size();
    const auto id = std::from_chars(text.data(), end, reg);
    if (id.ec != std::errc{} || id.ptr == end || *id.ptr != ']' || reg >= kRegisterCount) return {};
    text.remove_prefix(size_t(id.ptr - text.data()) + 1);
  } else if (text.size() >= 2 && text.front() == 'v') {
    const std::string_view names = "abcr";
    const size_t lane = names.find(text[1]);
    if (lane == names.npos) return {};
    reg = kVa + unsigned(lane);
    text.remove_prefix(2);
  } else {
    return {};
  }
  if (negative) {
    if (!text.starts_with(')')) return {};
    text.remove_prefix(1);
  }
  if (text.empty()) return Operand{reg, kChannels};
  if (!text.starts_with('.') || text.size() < 2 || text.size() > 5 ||
      text.substr(1).find_first_not_of(kChannels) != text.npos) return {};
  return Operand{reg, text.substr(1)};
}

inline Lanes Swizzle(const Live& live, Operand operand) {
  Lanes result = 0;
  for (size_t i = 0; i < operand.lanes.size(); ++i)
    if (live[operand.reg] & Mask(operand.lanes.substr(i, 1))) result |= Lanes(1u << i);
  return result;
}

inline std::string_view Assigned(std::string_view text, std::string_view prefix) {
  if (!text.starts_with(prefix) || !text.ends_with(';')) return {};
  text.remove_prefix(prefix.size());
  text.remove_suffix(1);
  return text;
}

inline bool IsBoundary(char c) {
  return !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_');
}

// Unknown expressions reading the candidate are deliberately excluded. In
// particular, no change is made if the data reaches a scalar condition, UV
// calculation, dot product or other non-color operation before the gain.
inline bool ReadsLive(std::string_view text, const Live& live) {
  for (size_t i = 0; i < text.size(); ++i) {
    if (i && !IsBoundary(text[i - 1])) continue;
    const auto rest = text.substr(i);
    size_t end = 0;
    if (rest.starts_with("r[")) {
      end = rest.find(']');
      if (end == rest.npos) continue;
      ++end;
    } else if (rest.size() >= 2 && rest[0] == 'v' &&
               std::string_view("abcr").find(rest[1]) != rest.npos) {
      end = 2;
    } else {
      continue;
    }
    if (end < rest.size() && rest[end] == '.') {
      ++end;
      while (end < rest.size() && kChannels.find(rest[end]) != kChannels.npos) ++end;
    }
    if (end < rest.size() && !IsBoundary(rest[end])) continue;
    if (const auto operand = ReadOperand(rest.substr(0, end)); operand && Swizzle(live, *operand))
      return true;
  }
  return false;
}

inline bool AllowedControl(std::string_view text) {
  return text == "if (!done) {" ||
         (!text.starts_with("if") && !text.starts_with("else") && !text.starts_with("} else") &&
          !text.starts_with("while") && !text.starts_with("for") && !text.starts_with("return") &&
          !text.starts_with("discard") && !text.starts_with("break") && !text.starts_with("continue"));
}

struct Gain { size_t input; Lanes rgbLanes; };

inline bool LastRgbWrite(const std::vector<Line>& lines, size_t write) {
  for (size_t i = write + 1; i < lines.size(); ++i) {
    const auto text = lines[i].text;
    const size_t eq = text.find(" = ");
    if (eq == text.npos) continue;
    const auto target = text.substr(0, eq);
    if (target == "color0" ||
        (target.starts_with("color0.") && (Mask(target.substr(7)) & Mask(kRgb))))
      return false;
  }
  return true;
}

// Verify the RGB gain before the final direct export or RGBM repack. In
// particular, merely declaring or accessing PC[0] does not prove its role.
inline std::optional<Gain> FinalGain(const std::vector<Line>& lines) {
  std::optional<Gain> gain;
  for (size_t i = 1; i + 2 < lines.size(); ++i) {
    const auto coeff = lines[i].text;
    const bool shifted = coeff == "vec4 vb = PC[0].xxyz;";
    if (!shifted && coeff != "vec4 vb = PC[0].xyzz;") continue;
    if (gain || lines[i + 1].text != "vec4 vr = va * vb;") return {};
    const auto input = ReadOperand(Assigned(lines[i - 1].text, "vec4 va = "));
    if (!input || input->reg >= kRegisterCount ||
        (shifted ? input->lanes != "xxyz" : input->lanes != "xyzz" && input->lanes != "xzyy"))
      return {};
    size_t write = i + 2;
    for (; write < lines.size(); ++write) {
      const auto text = lines[write].text;
      if (text == "{" || text == "}") return {};
      if (text.ends_with(shifted ? " = vr.yzw;" : " = vr.xyz;")) break;
    }
    if (write >= lines.size()) return {};
    const Lanes rgbLanes = shifted ? Lanes(0xE) : Lanes(0x7);
    if (lines[write].text == "color0.xyz = vr.xyz;" && !shifted) {
      if (!LastRgbWrite(lines, write)) return {};
      gain = Gain{i - 1, rgbLanes};
      continue;
    }
    const auto target = ReadOperand(lines[write].text.substr(0, lines[write].text.find(" = ")));
    if (!target || target->reg >= kRegisterCount || target->lanes != (shifted ? "yzw" : "xyz")) return {};
    bool packed = false;
    for (size_t j = write + 1; j + 3 < lines.size(); ++j) {
      const auto op = lines[j].text;
      const size_t eq = op.find(" = ");
      if (eq == op.npos) continue;
      if (const auto dst = ReadOperand(op.substr(0, eq)); dst && dst->reg == target->reg &&
          (Mask(dst->lanes) & Mask(target->lanes))) return {};
      const auto color = ReadOperand(Assigned(op, "vec4 va = "));
      const auto factor = ReadOperand(Assigned(lines[j + 1].text, "vec4 vb = "));
      if (!color || color->reg != target->reg ||
          color->lanes != (shifted ? "yzww" : "xyzz") ||
          !factor || factor->reg >= kRegisterCount ||
          (factor->lanes != "xxxx" && factor->lanes != "yyyy") ||
          lines[j + 2].text != "vec4 vr = va * vb;") continue;
      for (size_t k = j + 3; k < lines.size() && lines[k].text != "}" && lines[k].text != "{"; ++k)
        if (lines[k].text == "color0.xyz = vr.xyz;") {
          if (!LastRgbWrite(lines, k)) return {};
          packed = true;
          break;
        }
      if (packed) break;
    }
    if (!packed) return {};
    gain = Gain{i - 1, rgbLanes};
  }
  return gain;
}

inline std::optional<unsigned> StubRgbRegister(const std::vector<Line>& lines, size_t at) {
  if (at + 3 >= lines.size()) return {};
  unsigned reg = 0;
  for (size_t i = 0; i < 3; ++i) {
    const auto line = lines[at + i + 1].text;
    const size_t eq = line.find(" = tex.");
    if (eq == line.npos) return {};
    const auto dst = ReadOperand(line.substr(0, eq));
    const auto channel = kRgb.substr(i, 1);
    if (!dst || dst->reg >= kRegisterCount || dst->lanes != channel ||
        Assigned(line.substr(eq), " = tex.") != channel || (i && dst->reg != reg)) return {};
    reg = dst->reg;
  }
  return reg;
}

inline bool ReachesGain(const std::vector<Line>& lines, size_t begin, unsigned reg, Gain gain) {
  Live live{};
  live[reg] = Mask(kRgb);
  for (size_t i = begin; i < gain.input; ++i) {
    auto text = lines[i].text;
    if (!AllowedControl(text)) return false;
    if (text == "{" || text == "}" || text == "if (!done) {") {
      for (size_t k = kVa; k <= kVr; ++k) live[k] = 0;
      continue;
    }
    if (text.starts_with("vec4 ")) text.remove_prefix(5);
    const size_t eq = text.find(" = ");
    if (eq == text.npos || !text.ends_with(';')) {
      if (ReadsLive(text, live)) return false;
      continue;
    }
    const auto dst = ReadOperand(text.substr(0, eq));
    const auto value = text.substr(eq + 3, text.size() - eq - 4);
    if (!dst) {
      if (ReadsLive(value, live)) return false;
      continue;
    }

    Lanes input = 0;
    if (auto operand = ReadOperand(value)) {
      input = Swizzle(live, *operand);
      if (input && operand->lanes.size() != dst->lanes.size()) return false;
    } else if (dst->reg == kVr && (value == "va * vb" || value == "va * vb + vc")) {
      if (live[kVa] && live[kVb]) return false;
      input = live[kVa] | live[kVb];
      if (value.ends_with("+ vc")) input |= live[kVc];
    } else if (dst->reg == kVr && value == "va + vb") {
      input = live[kVa] | live[kVb];
    } else if (ReadsLive(value, live)) {
      return false;
    }
    Lanes written = 0;
    for (size_t k = 0; k < dst->lanes.size(); ++k)
      if (input & (1u << k)) written |= Mask(dst->lanes.substr(k, 1));
    live[dst->reg] = Lanes((live[dst->reg] & ~Mask(dst->lanes)) | written);
  }
  const auto input = ReadOperand(Assigned(lines[gain.input].text, "vec4 va = "));
  return input && (Swizzle(live, *input) & gain.rgbLanes) == gain.rgbLanes;
}

}  // namespace cube_radiance

struct CubeRadianceAudit {
  bool finalGain = false;
  unsigned stubs = 0;
  unsigned rgbStubs = 0;
  unsigned limited = 0;
};

// The input is ESSL emitted by the Xenos translator, before scalarization.
// Scale only RGB of a missing cube sample proven to supply final lighting.
inline CubeRadianceAudit LimitMissingCubeRadiance(std::string& source) {
  using namespace cube_radiance;
  CubeRadianceAudit audit;
  if (source.find(kStub) == source.npos) return audit;
  const auto lines = Lines(source);
  const auto gain = FinalGain(lines);
  audit.finalGain = gain.has_value();
  std::vector<size_t> replacements;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].text != kStub) continue;
    ++audit.stubs;
    if (const auto reg = StubRgbRegister(lines, i)) {
      ++audit.rgbStubs;
      if (gain && i + 4 <= gain->input && ReachesGain(lines, i + 4, *reg, *gain))
        replacements.push_back(lines[i].offset);
    }
  }
  constexpr std::string_view bounded =
      "vec4 tex = vec4(vec3(0.5 / max(1.0, max(PC[0].x, max(PC[0].y, PC[0].z)))), 1.0);";
  for (auto it = replacements.rbegin(); it != replacements.rend(); ++it)
    source.replace(*it, kStub.size(), bounded);
  audit.limited = unsigned(replacements.size());
  return audit;
}

}  // namespace nier::render
