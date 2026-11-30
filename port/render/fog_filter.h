#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nier::render {
namespace fog {

constexpr std::string_view kChannels = "xyzw";
constexpr std::string_view kOpacity = "clamp(sa - sb, 0.0, 1.0)";

inline std::string_view Trim(std::string_view s) {
  const size_t first = s.find_first_not_of(" \t\r");
  return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

struct Line {
  std::string_view text;
  size_t offset;
};

struct Register {
  std::string_view id, mask;
};

inline std::optional<Register> ReadRegister(std::string_view text) {
  if (text.empty()) return std::nullopt;
  const size_t dot = text.find('.');
  if (dot == text.npos || dot == 0 || dot + 1 == text.size()) return std::nullopt;
  const auto id = text.substr(0, dot);
  auto index = id.substr(1);
  if (id.front() == 'r' && index.size() > 2 && index.front() == '[' && index.back() == ']')
    index = index.substr(1, index.size() - 2);
  else if (id.front() != 'v') return std::nullopt;
  const auto mask = text.substr(dot + 1);
  if (index.empty() || index.find_first_not_of("0123456789") != index.npos ||
      mask.find_first_not_of(kChannels) != mask.npos) return std::nullopt;
  return Register{id, mask};
}

inline std::optional<float> LiteralLane(std::string_view text, unsigned lane = 0) {
  if (text.starts_with("vec4(")) {
    const size_t end = text.find(").");
    if (end == text.npos || end + 2 + lane >= text.size()) return std::nullopt;
    const size_t channel = kChannels.find(text[end + 2 + lane]);
    if (channel == kChannels.npos) return std::nullopt;
    text = text.substr(5, end - 5);
    for (size_t i = 0; i < channel; ++i) {
      const size_t comma = text.find(',');
      if (comma == text.npos) return std::nullopt;
      text.remove_prefix(comma + 1);
    }
    text = text.substr(0, text.find(','));
  }
  text = Trim(text);
  if (text.empty()) return std::nullopt;
  float value = 0;
  const char* end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
  return value;
}

inline bool Control(std::string_view text) {
  return text.starts_with("if ") || text.starts_with("while ") || text.starts_with("for ") ||
         text.starts_with("else") || text.starts_with("} else") || text.starts_with("return");
}

inline std::optional<size_t> LastWrite(const std::vector<Line>& lines, size_t before, Register reg) {
  const size_t limit = before > 32 ? before - 32 : 0;
  for (size_t i = before; i > limit;) {
    const auto text = lines[--i].text;
    // The translator keeps done set after a return. Entering the next
    // fall-through block implies the previous !done block ran too.
    if (Control(text) && text != "if (!done) {") break;
    const size_t equal = text.find(" = ");
    if (equal == text.npos) continue;
    const auto target = text.substr(0, equal);
    if (target == reg.id) return i;
    const auto lhs = ReadRegister(target);
    if (lhs && lhs->id == reg.id && lhs->mask.find(reg.mask) != lhs->mask.npos) return i;
  }
  return std::nullopt;
}

inline std::optional<size_t> Definition(const std::vector<Line>& lines, size_t before, std::string_view prefix) {
  while (before) {
    const auto text = lines[--before].text;
    if (text.starts_with(prefix)) return before;
    if (text == "{" || text == "}" || Control(text)) break;
  }
  return std::nullopt;
}

inline std::string_view Assigned(std::string_view line, std::string_view prefix) {
  if (!line.starts_with(prefix) || !line.ends_with(';')) return {};
  line.remove_prefix(prefix.size());
  line.remove_suffix(1);
  return line;
}

inline std::optional<Register> NegativeLane(std::string_view s, unsigned component) {
  if (!s.starts_with("(-r[")) return std::nullopt;
  const size_t end = s.find(").");
  if (end == s.npos || end + 2 + component >= s.size()) return std::nullopt;
  const auto lane = s.substr(end + 2 + component, 1);
  if (kChannels.find(lane) == kChannels.npos) return std::nullopt;
  return Register{s.substr(2, end - 2), lane};
}

inline bool ExportsFog(const std::vector<Line>& lines, size_t at) {
  std::optional<Register> output;
  size_t written = at + 1;
  for (; written < lines.size(); ++written) {
    const auto text = lines[written].text;
    if (text == "{" || text == "}" || Control(text)) return false;
    const size_t assignment = text.find(" = vec4(sr).");
    if (assignment != text.npos) {
      output = ReadRegister(text.substr(0, assignment));
      break;
    }
  }
  if (!output || output->mask.size() != 1) return false;
  if (output->id.starts_with('v')) return true;
  const size_t end = std::min(lines.size(), written + 25);
  for (size_t i = written + 4; i < end; ++i) {
    const auto text = lines[i].text;
    if (!text.starts_with('v')) continue;
    const size_t assignment = text.find(" = vr.");
    if (assignment == text.npos || !ReadRegister(text.substr(0, assignment)) ||
        lines[i-1].text != "vec4 vr = max(va, vb);") continue;
    const auto a = Assigned(lines[i-3].text, "vec4 va = ");
    const auto b = Assigned(lines[i-2].text, "vec4 vb = ");
    if (a != b || a.substr(0, a.find('.')) != output->id ||
        LastWrite(lines, i - 3, *output) != written) continue;
    const auto lanes = a == output->id ? kChannels : a.substr(a.find('.') + 1);
    const auto exported = Assigned(text.substr(assignment), " = vr.");
    for (const char lane : exported) {
      const size_t n = kChannels.find(lane);
      if (n < lanes.size() && lanes[n] == output->mask.front()) return true;
    }
  }
  return false;
}

inline bool FogOpacityAt(const std::vector<Line>& lines, size_t at) {
  const auto subtract = Assigned(lines[at - 1].text, "float sa = ");
  const size_t delimiter = subtract.find(", sb = ");
  if (delimiter == subtract.npos || LiteralLane(subtract.substr(0, delimiter)) != 1.0f) return false;
  const auto exp = ReadRegister(subtract.substr(delimiter + 7));
  if (!exp || exp->mask.size() != 1) return false;
  const auto expWrite = LastWrite(lines, at - 1, *exp);
  if (!expWrite || lines[*expWrite].text.find(" = vec4(sr).") == std::string_view::npos) return false;
  const auto expOp = Definition(lines, *expWrite, "float sr = ");
  if (!expOp || *expOp == 0 || lines[*expOp].text != "float sr = exp2(sa);") return false;
  const auto expInput = Assigned(lines[*expOp - 1].text, "float sa = ");
  const auto scaled = ReadRegister(expInput.substr(0, expInput.find(", sb = ")));
  if (!scaled || scaled->mask.size() != 1) return false;
  const auto scaledWrite = LastWrite(lines, *expOp - 1, *scaled);
  if (!scaledWrite) return false;
  const auto product = Definition(lines, *scaledWrite, "vec4 vr = ");
  if (!product || *product < 2 || lines[*product].text != "vec4 vr = va * vb;") return false;

  const auto store = lines[*scaledWrite].text;
  const size_t equal = store.find(" = vr.");
  if (equal == store.npos) return false;
  const auto dst = ReadRegister(store.substr(0, equal));
  const auto rhs = Assigned(store.substr(equal), " = vr.");
  if (!dst || rhs.size() != dst->mask.size()) return false;
  const size_t channel = dst->mask.find(scaled->mask);
  if (channel == dst->mask.npos) return false;
  const size_t lane = kChannels.find(rhs[channel]);
  if (lane == kChannels.npos) return false;
  const auto a = Assigned(lines[*product - 2].text, "vec4 va = ");
  const auto b = Assigned(lines[*product - 1].text, "vec4 vb = ");
  const auto negative = NegativeLane(a, unsigned(lane));
  const auto coefficient = LiteralLane(b, unsigned(lane));
  if (!negative || !coefficient || !(std::abs(*coefficient - 1.44269502f) <= 1e-6f)) return false;
  const auto maxWrite = LastWrite(lines, *product - 2, *negative);
  if (!maxWrite) return false;
  const auto scalar = Definition(lines, *maxWrite, "float sr = ");
  const auto vector = Definition(lines, *maxWrite, "vec4 vr = ");
  const auto maxStore = lines[*maxWrite].text;
  const bool maximum = (scalar && maxStore.find(" = vec4(sr).") != maxStore.npos &&
                        lines[*scalar].text == "float sr = max(sa, sb);") ||
                       (vector && maxStore.find(" = vr.") != maxStore.npos &&
                        lines[*vector].text == "vec4 vr = max(va, vb);");
  return maximum && ExportsFog(lines, at);
}

}  // namespace fog

// The generated VS computes fog as saturate(1 - exp2(-log2(e) * max(a,b))).
// Trace the last writes to the exact lanes so unrelated clamp/exp2 pairs stay intact.
inline unsigned DisableDistanceFog(std::string& source) {
  if (source.find(fog::kOpacity) == source.npos || source.find("1.442695") == source.npos) return 0;
  const std::string_view text(source);
  std::vector<fog::Line> lines;
  for (size_t start = 0; start < text.size();) {
    size_t end = text.find('\n', start);
    if (end == text.npos) end = text.size();
    const auto line = fog::Trim(text.substr(start, end - start));
    if (!line.empty()) lines.push_back({line, size_t(line.data() - text.data())});
    start = end + 1;
  }
  std::vector<size_t> terms;
  for (size_t i = 1; i < lines.size(); ++i) {
    if (fog::Assigned(lines[i].text, "float sr = ") == fog::kOpacity && fog::FogOpacityAt(lines, i))
      terms.push_back(lines[i].offset + std::string_view("float sr = ").size());
  }
  for (auto it = terms.rbegin(); it != terms.rend(); ++it) source.replace(*it, fog::kOpacity.size(), "0.0");
  return unsigned(terms.size());
}

inline bool PreserveShaderFog(uint64_t key, std::string_view except) {
  while (!except.empty()) {
    const size_t delimiter = except.find(',');
    const auto token = fog::Trim(except.substr(0, delimiter));
    uint64_t id = 0;
    if (!token.empty()) {
      const char* end = token.data() + token.size();
      const auto parsed = std::from_chars(token.data(), end, id, 16);
      if (parsed.ec == std::errc{} && parsed.ptr == end && id == key) return true;
    }
    if (delimiter == except.npos) break;
    except.remove_prefix(delimiter + 1);
  }
  return false;
}

}  // namespace nier::render
