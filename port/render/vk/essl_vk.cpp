#include "essl_vk.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace nier::render::vk {
namespace {

struct Decl {
  std::string type, name;
  uint32_t count = 0;  // 0 = escalar/vetor simples
};

bool ParseUniform(const std::string& line, Decl& d);
// "uniform mediump vec4 a,b;" (variante HDR8): uma Decl por nome
bool ParseUniforms(const std::string& line, std::vector<Decl>& out) {
  Decl d;
  if (!ParseUniform(line, d)) return false;
  if (d.name.find(',') == std::string::npos) { out.push_back(d); return true; }
  std::string all = d.name; size_t at = 0;
  while (at <= all.size()) {
    size_t e = all.find(',', at); if (e == std::string::npos) e = all.size();
    Decl x = d; x.name = all.substr(at, e - at);
    while (!x.name.empty() && x.name.front() == ' ') x.name.erase(0, 1);
    while (!x.name.empty() && x.name.back() == ' ') x.name.pop_back();
    if (!x.name.empty()) out.push_back(x);
    at = e + 1;
  }
  return true;
}
bool ParseUniform(const std::string& line, Decl& d) {
  // "uniform <tipo> <nome>[<n>];" (o tradutor gera uma declaração por linha, sem qualificador de precisão)
  if (line.compare(0, 8, "uniform ") != 0) return false;
  size_t a = 8;
  for (const char* q : {"lowp ", "mediump ", "highp "}) if (line.compare(a, std::strlen(q), q) == 0) a += std::strlen(q);
  size_t b = line.find(' ', a);
  if (b == std::string::npos) return false;
  d.type = line.substr(a, b - a);
  size_t c = line.find(';', b);
  if (c == std::string::npos) return false;
  std::string rest = line.substr(b + 1, c - b - 1);
  size_t br = rest.find('[');
  if (br != std::string::npos) {
    d.name = rest.substr(0, br);
    d.count = uint32_t(std::strtoul(rest.c_str() + br + 1, nullptr, 10));
  } else {
    d.name = rest;
    d.count = 0;
  }
  while (!d.name.empty() && d.name.back() == ' ') d.name.pop_back();
  return !d.name.empty();
}

uint32_t Components(const std::string& t) {
  if (t == "vec4" || t == "ivec4" || t == "bvec4") return 4;
  if (t == "vec3" || t == "ivec3" || t == "bvec3") return 3;
  if (t == "vec2" || t == "ivec2" || t == "bvec2") return 2;
  return 1;
}

void ReplaceAll(std::string& s, const std::string& from, const std::string& to) {
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
}

// Troca identificador inteiro (não dentro de outro nome).
void ReplaceWord(std::string& s, const std::string& from, const std::string& to) {
  auto isId = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_'; };
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos;) {
    bool before = at > 0 && isId(s[at - 1]);
    bool after = at + from.size() < s.size() && isId(s[at + from.size()]);
    if (!before && !after) { s.replace(at, from.size(), to); at += to.size(); }
    else at += from.size();
  }
}

bool PsHighp() { static bool on = std::getenv("NXGL_PS_HIGHP") != nullptr; return on; }  // A/B: PS em highp (antigo)

}  // namespace

const UniformSlot* Converted::Find(const char* name) const {
  for (const auto& u : uniforms) if (u.name == name) return &u;
  return nullptr;
}

Converted ConvertEssl(const std::string& essl, Stage stage) {
  Converted out;
  const bool vs = stage == Stage::Vertex;
  std::vector<Decl> blockDecls;
  std::ostringstream body;
  std::istringstream in(essl);
  std::string line;
  bool sawVersion = false;
  while (std::getline(in, line)) {
    if (line.compare(0, 8, "#version") == 0) { sawVersion = true; continue; }
    if (line.compare(0, 11, "#extension ") == 0) continue;  // GLES2 (derivadas, etc.): núcleo no 310 es
    std::vector<Decl> decls;
    if (ParseUniforms(line, decls)) {
      for (const Decl& d : decls) {
      if (d.type == "sampler2D" || d.type == "samplerCube") {
        uint32_t slot = d.name.size() > 1 && d.name[0] == 'T' ? uint32_t(std::strtoul(d.name.c_str() + 1, nullptr, 10)) : 31;
        out.samplerMask |= 1u << (slot & 31);
        // VS e PS compartilham o set 1: no VS o slot sobe 32 (fetch de vértice é outro banco no Xenos)
        // PS: precisão padrão do shader (mediump, como no GLES2): um operando highp promove a conta inteira para FP32
        body << "layout(set = 1, binding = " << (vs ? slot + 32 : slot) << ") uniform " << (vs || PsHighp() ? "highp " : "") << d.type << " " << d.name << ";\n";
      } else {
        blockDecls.push_back(d);
      }
      }
      continue;
    }
    if (line.compare(0, 10, "attribute ") == 0) {
      // "attribute vec4 a<n>;"
      size_t a = line.rfind(' ');
      std::string name = line.substr(a + 1, line.find(';') - a - 1);
      uint32_t loc = name.size() > 1 && name[0] == 'a' && name[1] >= '0' && name[1] <= '9' ? uint32_t(std::strtoul(name.c_str() + 1, nullptr, 10)) : 15;
      out.inputMask |= 1u << (loc & 31);
      body << "layout(location = " << loc << ") in " << line.substr(10) << "\n";
      continue;
    }
    if (line.compare(0, 8, "varying ") == 0) {
      size_t a = line.rfind(' ');
      std::string name = line.substr(a + 1, line.find(';') - a - 1);
      uint32_t loc = name.size() > 1 && name[0] == 'v' && name[1] >= '0' && name[1] <= '9' ? uint32_t(std::strtoul(name.c_str() + 1, nullptr, 10)) : 15;
      out.varyingMask |= 1u << (loc & 31);
      body << "layout(location = " << loc << ") " << (vs ? "out " : "in ") << line.substr(8) << "\n";
      continue;
    }
    if (vs && line.find("gl_Position = vec4(opos.x, -opos.y, 2.0 * opos.z - opos.w, opos.w);") != std::string::npos) {
      // Vulkan: profundidade 0..1 como no D3D; Y invertido continua (linha 0 da memória = topo, igual ao caminho GL)
      body << "    gl_Position = vec4(opos.x, -opos.y, opos.z, opos.w);\n";
      continue;
    }
    body << line << "\n";
  }
  (void)sawVersion;  // sem #version = ESSL 1.00 (blit do renderer)

  // Bloco std140: arrays de vec4 primeiro, depois vec4, vec2 e escalares (deslocamentos calculados aqui).
  std::stable_sort(blockDecls.begin(), blockDecls.end(), [](const Decl& a, const Decl& b) {
    auto rank = [](const Decl& d) { return d.count ? 0 : Components(d.type) == 4 ? 1 : Components(d.type) == 3 ? 2 : Components(d.type) == 2 ? 3 : 4; };
    return rank(a) < rank(b);
  });
  std::ostringstream block;
  uint32_t offset = 0;
  for (const auto& d : blockDecls) {
    uint32_t comps = Components(d.type);
    uint32_t align = d.count ? 16 : comps == 1 ? 4 : comps == 2 ? 8 : 16;
    offset = (offset + align - 1) & ~(align - 1);
    UniformSlot s;
    s.name = d.name; s.offset = offset; s.count = d.count ? d.count : 1; s.components = comps;
    s.isInt = d.type[0] == 'i' || d.type[0] == 'b';
    out.uniforms.push_back(s);
    if (d.count) {
      if (comps != 4) { out.error = "array de uniforme que não é vec4: " + d.name; return out; }
      offset += 16 * d.count;
    } else {
      offset += comps == 3 ? 12 : 4 * comps;
    }
    block << "    " << (d.count && (vs || PsHighp()) ? "highp " : "") << d.type << " " << d.name;
    if (d.count) block << "[" << d.count << "]";
    block << ";\n";
  }
  out.uniformBytes = std::max<uint32_t>(16, (offset + 15) & ~15u);

  std::string src = "#version 310 es\n";
  std::string b = body.str();
  if (vs) {
    // Textura no VS (paleta de ossos 1024x1 float4): a Mali-G31 lê textura no VS, sem a emulação da Mali-450.
    // O tradutor deixa um esboço "return vec4(0.0)" (ou, em versões antigas, só a chamada): vira textureLod real
    // no set 1, binding 32 + slot.
    for (int t = 0; t < 32; ++t) {
      std::string n = std::to_string(t), call = "nx_sample" + n + "(";
      if (b.find(call) == std::string::npos) continue;
      std::string stubHead = "vec4 nx_sample" + n + "(vec2 uv) {";
      std::string stub0 = stubHead + " return vec4(0.0); }\n";
      if (b.find(stubHead) != std::string::npos && b.find(stub0) == std::string::npos) continue;  // já definida (skinning na CPU / emulação)
      std::string def = "layout(set = 1, binding = " + std::to_string(32 + t) + ") uniform highp sampler2D VT" + n + ";\n"
                        "highp vec4 nx_sample" + n + "(highp vec2 uv) { return textureLod(VT" + n + ", uv, 0.0); }\n";
      std::string stub = "vec4 nx_sample" + n + "(vec2 uv) { return vec4(0.0); }\n";
      size_t at = b.find(stub);
      if (at != std::string::npos) b.replace(at, stub.size(), def);
      else {
        size_t m = b.find("void main()");
        if (m == std::string::npos) { out.error = "VS sem main"; return out; }
        b.insert(m, def);
      }
      out.samplerMask |= 1u << t;
    }
  }
  // precisão: as 3 linhas do tradutor vêm antes de qualquer uso; o bloco entra logo depois delas
  size_t afterPrecision = 0;
  for (size_t at = 0; (at = b.find("precision ", at)) != std::string::npos; ) {
    size_t eol = b.find('\n', at);
    if (eol == std::string::npos) break;
    afterPrecision = eol + 1; at = eol + 1;
    if (b.compare(afterPrecision, 10, "precision ") != 0) break;
  }
  std::string head = b.substr(0, afterPrecision), tail = b.substr(afterPrecision);
  src += head;
  if (!blockDecls.empty())
    src += std::string("layout(std140, set = 0, binding = ") + (vs ? "0" : "1") + ") uniform " + (vs ? "NxVsU" : "NxPsU") + " {\n" + block.str() + "};\n";
  if (!vs) src += "layout(location = 0) out vec4 nx_FragColor;\n";
  src += tail;
  if (!vs) ReplaceWord(src, "gl_FragColor", "nx_FragColor");
  ReplaceAll(src, "texture2DLod(", "textureLod(");
  ReplaceAll(src, "texture2DProj(", "textureProj(");
  ReplaceAll(src, "texture2D(", "texture(");
  ReplaceAll(src, "textureCube(", "texture(");
  if (const char* fp = std::getenv("NXGL_FORCE_PRECISION")) {  // A/B: highp|lowp no lugar do mediump do tradutor
    ReplaceAll(src, "precision mediump float;", std::string("precision ") + fp + " float;");
  }
  out.source = std::move(src);
  out.ok = true;
  return out;
}

}  // namespace nier::render::vk
