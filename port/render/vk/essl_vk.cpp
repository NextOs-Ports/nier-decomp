#include "essl_vk.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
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

// Descarte antecipado (PS): o kill do Xenos (dissolver, recorte) costuma vir perto do fim do shader. Reordena os blocos
// do tradutor: primeiro só os blocos de que a condição do kill depende (dependência por componente de registrador),
// depois o kill, depois o resto — sem duplicar conta. Qualquer construção fora do padrão (if/for/predicado) ou conflito
// de ordem que não se resolva incluindo o bloco na fatia deixa o shader como está. Mesma conta, mesmos pixels descartados.
namespace ek {
struct Block { std::vector<std::string> lines; std::set<std::string> reads, writes; bool kill = false; };

bool IsId(char c) { return std::isalnum(uint8_t(c)) || c == '_'; }

// registrador: r<N>, r[<N>], ps, p, addr; componentes pelo swizzle seguinte (pulando ')')
void Refs(const std::string& e, std::set<std::string>& out) {
  for (size_t i = 0; i < e.size(); ++i) {
    if (i && IsId(e[i - 1])) continue;
    std::string reg; size_t j = i;
    if (e[i] == 'r' && i + 1 < e.size() && (std::isdigit(uint8_t(e[i + 1])) || e[i + 1] == '[')) {
      j = i + 1; bool br = e[j] == '['; if (br) ++j;
      size_t d0 = j; while (j < e.size() && std::isdigit(uint8_t(e[j]))) ++j;
      if (j == d0) continue;
      reg = "r" + e.substr(d0, j - d0);
      if (br) { if (j >= e.size() || e[j] != ']') { out.insert("?"); continue; } ++j; }
      if (j < e.size() && IsId(e[j])) continue;
    } else if (!e.compare(i, 2, "ps") && (i + 2 >= e.size() || !IsId(e[i + 2]))) { out.insert("ps"); i += 1; continue; }
    else if (!e.compare(i, 3, "ps_")) { size_t q = i + 3; while (q < e.size() && std::isdigit(uint8_t(e[q]))) ++q; out.insert(e.substr(i, q - i)); i = q - 1; continue; }
    else if (!e.compare(i, 4, "addr") && (i + 4 >= e.size() || !IsId(e[i + 4]))) { out.insert("addr"); i += 3; continue; }
    else if (e[i] == 'p' && (i + 1 >= e.size() || !IsId(e[i + 1]))) { out.insert("p"); continue; }
    else continue;
    size_t k = j; while (k < e.size() && e[k] == ')') ++k;
    std::string comps = "xyzw";
    if (k < e.size() && e[k] == '.') { size_t m = k + 1; std::string sw; while (m < e.size() && std::strchr("xyzw", e[m]) && e[m]) sw += e[m++]; if (!sw.empty() && (m >= e.size() || !IsId(e[m]))) comps = sw; }
    for (char c : comps) out.insert(reg + "." + c);
    i = j - 1;
  }
}

// "<lhs> = <rhs>;" do bloco: escritas no lhs (registrador/ps/saída), leituras no rhs
bool Parse(Block& b) {
  for (const std::string& raw : b.lines) {
    std::string l = raw; while (!l.empty() && (l[0] == ' ')) l.erase(0, 1);
    if (l.empty()) continue;
    if (l.find("discard;") != std::string::npos) {
      if (l.compare(0, 4, "if (") || l.find("!pass") != std::string::npos) return false;
      Refs(l.substr(4), b.reads); b.kill = true; continue;
    }
    if (!l.compare(0, 3, "if ") || !l.compare(0, 4, "for ") || !l.compare(0, 5, "while") || !l.compare(0, 4, "else")) return false;
    size_t eq = l.find(" = ");
    if (eq == std::string::npos || l.back() != ';') return false;
    std::string lhs = l.substr(0, eq), rhs = l.substr(eq + 3);
    // locais do bloco (declarados aqui)
    if (!lhs.compare(0, 5, "vec4 ") || !lhs.compare(0, 6, "float ") || !lhs.compare(0, 4, "int ") || !lhs.compare(0, 5, "bool ")) {
      Refs(rhs, b.reads);  // "float sa = X, sb = Y;" -> rhs contém as duas expressões
      continue;
    }
    if (!lhs.compare(0, 6, "color0") || !lhs.compare(0, 6, "odepth") || !lhs.compare(0, 12, "gl_FragDepth") || !lhs.compare(0, 6, "odummy")) {
      b.writes.insert("out:" + lhs); Refs(rhs, b.reads); continue;
    }
    if (lhs == "done") return false;
    std::set<std::string> w; Refs(lhs, w);
    if (w.empty() || w.count("?")) return false;
    for (auto& x : w) b.writes.insert(x);
    Refs(rhs, b.reads);
  }
  return !b.reads.count("?");
}

bool Overlap(const std::set<std::string>& a, const std::set<std::string>& b) {
  for (auto& x : a) if (b.count(x)) return true;
  return false;
}
}  // namespace ek

static bool EkWhy(int why) { static bool dbg = std::getenv("NXGL_EK_DEBUG") != nullptr; if (dbg) std::fprintf(stderr, "[nxgl-ek] recusado no ponto %d\n", why); return false; }
bool EarlyKill(std::string& src) {
  size_t m = src.find("void main()");
  if (m == std::string::npos) return EkWhy(1);
  size_t open = src.find('{', m), close = src.rfind('}');
  if (open == std::string::npos || close == std::string::npos || close <= open) return EkWhy(2);
  std::string body = src.substr(open + 1, close - open - 1);
  // linhas; blocos internos = linhas entre "    {" e "    }" (4 espaços); grupos do nível de cima = "{" / "}"
  std::vector<std::string> lines; { std::istringstream in(body); std::string l; while (std::getline(in, l)) lines.push_back(l); }
  std::vector<std::string> head; std::vector<ek::Block> blocks; std::vector<std::string> tail;
  size_t i = 0;
  while (i < lines.size() && lines[i] != "{") head.push_back(lines[i++]);
  bool inGroup = false; ek::Block cur; bool inBlock = false; bool after = false;
  for (; i < lines.size(); ++i) {
    const std::string& l = lines[i];
    if (after) { tail.push_back(l); continue; }
    if (!inBlock && l == "{") { if (inGroup) return EkWhy(3); inGroup = true; continue; }
    if (!inBlock && l == "}") { if (!inGroup) return EkWhy(4); inGroup = false; continue; }
    if (inGroup && !inBlock && l == "    {") { inBlock = true; cur = ek::Block{}; continue; }
    if (inBlock && l == "    }") { inBlock = false; blocks.push_back(cur); continue; }
    if (inBlock) { cur.lines.push_back(l); continue; }
    if (!inGroup) { after = true; tail.push_back(l); continue; }  // depois dos grupos (teste de alpha etc.)
    if (l.find_first_not_of(' ') == std::string::npos) continue;
    if (l.find("NIER_") != std::string::npos) continue;  // comentários marcadores dentro do grupo
    return EkWhy(5);  // instrução solta dentro do grupo: fora do padrão
  }
  if (inBlock || inGroup) return EkWhy(6);
  // ps (escalar anterior do Xenos) é escrito por quase todo bloco: um nome por definição, para a ordem não prender tudo
  {
    std::string curPs = "ps";
    for (size_t b = 0; b < blocks.size(); ++b) {
      bool defines = false;
      for (auto& l : blocks[b].lines) {
        size_t f = l.find_first_not_of(' ');
        if (f != std::string::npos && l.compare(f, 9, "ps = sr;") == 0) { defines = true; continue; }
        if (curPs != "ps") ReplaceWord(l, "ps", curPs);
      }
      if (defines) {
        std::string nn = "ps_" + std::to_string(b);
        for (auto& l : blocks[b].lines) { size_t f = l.find_first_not_of(' '); if (f != std::string::npos && l.compare(f, 9, "ps = sr;") == 0) l = l.substr(0, f) + nn + " = sr;"; }
        head.push_back("    float " + nn + " = 0.0;"); curPs = nn;
      }
    }
    if (curPs != "ps") tail.insert(tail.begin(), "    ps = " + curPs + ";");
  }
  size_t k = blocks.size();
  for (size_t b = 0; b < blocks.size(); ++b) { if (!ek::Parse(blocks[b])) { if (std::getenv("NXGL_EK_DEBUG")) { std::fprintf(stderr, "[nxgl-ek] bloco %zu:\n", b); for (auto& l : blocks[b].lines) std::fprintf(stderr, "  %s\n", l.c_str()); } } if (!ek::Parse(blocks[b])) return EkWhy(7); if (blocks[b].kill && k == blocks.size()) k = b; }
  if (k == blocks.size() || k < 2) return EkWhy(8);
  // bloco do kill: a parte A (locais + condição + discard) sobe; a parte B (o bloco sem o discard) fica no lugar
  {
    ek::Block A, B;
    bool seen = false, regWriteBefore = false;
    for (auto& l : blocks[k].lines) {
      bool isKill = l.find("discard;") != std::string::npos;
      if (!seen) A.lines.push_back(l);
      if (isKill) { seen = true; continue; }
      B.lines.push_back(l);
    }
    if (!ek::Parse(A) || !ek::Parse(B)) return EkWhy(20);
    regWriteBefore = !A.writes.empty();
    if (regWriteBefore) return EkWhy(21);
    B.kill = false;
    blocks[k] = A;
    blocks.insert(blocks.begin() + long(k) + 1, B);
  }
  // fatia: blocos antes do kill de que ele depende, mais os que precisam manter a ordem com eles
  std::vector<bool> in(k + 1, false); in[k] = true;
  for (bool changed = true; changed;) {
    changed = false;
    std::set<std::string> need;
    for (size_t b = k + 1; b-- > 0;) {
      if (in[b]) { for (auto& x : blocks[b].writes) need.erase(x); for (auto& x : blocks[b].reads) need.insert(x); continue; }
      if (ek::Overlap(blocks[b].writes, need)) { if (std::getenv("NXGL_EK_DEBUG")) std::fprintf(stderr, "[nxgl-ek] dep: bloco %zu\n", b); in[b] = true; changed = true; break; }
    }
    if (changed) continue;
    // ordem: bloco fora da fatia não pode escrever o que um bloco posterior da fatia escreve ou lê, nem ler o que ele escreve
    for (size_t b = 0; b < k && !changed; ++b) {
      if (in[b]) continue;
      for (size_t s = b + 1; s <= k; ++s) {
        if (!in[s]) continue;
        if (ek::Overlap(blocks[b].writes, blocks[s].writes) || ek::Overlap(blocks[b].writes, blocks[s].reads) || ek::Overlap(blocks[b].reads, blocks[s].writes)) {
          if (std::getenv("NXGL_EK_DEBUG")) { std::string w; for (auto& x : blocks[b].writes) if (blocks[s].writes.count(x) || blocks[s].reads.count(x)) w += x + " "; for (auto& x : blocks[b].reads) if (blocks[s].writes.count(x)) w += "R:" + x + " "; std::fprintf(stderr, "[nxgl-ek] ordem: bloco %zu entra por %zu (%s)\n", b, s, w.c_str()); }
          in[b] = true; changed = true; break; }
      }
    }
  }
  size_t moved = 0; for (size_t b = 0; b < k; ++b) moved += !in[b];
  if (!moved) return EkWhy(9);
  std::string out;
  for (auto& l : head) out += l + "\n";
  auto emit = [&](const ek::Block& b) { out += "{\n    {\n"; for (auto& l : b.lines) out += l + "\n"; out += "    }\n}\n"; };
  for (size_t b = 0; b <= k; ++b) if (in[b]) emit(blocks[b]);
  for (size_t b = 0; b < k; ++b) if (!in[b]) emit(blocks[b]);
  for (size_t b = k + 1; b < blocks.size(); ++b) emit(blocks[b]);
  for (auto& l : tail) out += l + "\n";
  src = src.substr(0, open + 1) + "\n    // descarte antecipado (nxgl): " + std::to_string(moved) + " de " + std::to_string(k) + " blocos depois do kill\n" + out + src.substr(close);
  return true;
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
  // nx_depth<n> (profundidade gravada em cor) nunca é ligado pelo renderer do NieR (só recebe 0 no link): o ramo de
  // decodificação em toda leitura de textura é morto e custava desvio, registradores e ocupação (malioc: caminho
  // longo ~3x o curto). NXGL_KEEP_DEPTH_DECODE=1 mantém.
  if (!std::getenv("NXGL_KEEP_DEPTH_DECODE")) ReplaceAll(src, "if(nx_depth", "if(false&&nx_depth");
  if (!vs && !std::getenv("NXGL_NO_EARLY_KILL")) EarlyKill(src);
  if (!vs && std::getenv("NXGL_AB_NOGAMMA")) ReplaceAll(src, "vec4 linear=nx_pwl_gamma(v);v.rgb=linear.rgb;", "");  // A/B: teto do custo da gama
  // VS sempre em highp: o tradutor declara mediump no VS também; no GLES2 o VS da Mali roda em 32 bits de qualquer jeito,
  // mas a Mali-G31 no Vulkan respeita o RelaxedPrecision — posição/ossos em 16 bits sumiam ou estouravam os personagens.
  // Teste de alfa por constante de especialização (o nxgl passa o modo do desenho no pipeline): a cadeia de 6
  // comparações com o uniforme custava ~3 ciclos por pixel na Mali-G31 (p515 das nuvens: 4,5 -> 1,38). 8 = desconhecido.
  if (!vs && !std::getenv("NXGL_AF_UNIFORM")) {
    const size_t a = src.find("    bool pass = alphaFunc == 7");
    const size_t b = a == std::string::npos ? a : src.find("if (!pass) discard;", a);
    const size_t m = src.find("void main()");
    if (a != std::string::npos && b != std::string::npos && m != std::string::npos && m < a) {
      std::string blk = src.substr(a, b - a);
      ReplaceAll(blk, "alphaFunc", "nx_afs");
      src = src.substr(0, a) + "    int nx_afs = nx_af < 8 ? nx_af : alphaFunc;\n" + blk + src.substr(b);
      src.insert(m, "layout(constant_id = 0) const int nx_af = 8;\n");
    }
  }
  if (vs && !std::getenv("NXGL_VS_MEDIUMP")) ReplaceAll(src, "precision mediump float;", "precision highp float;");
  if (vs && !std::getenv("NXGL_VS_MEDIUMP")) ReplaceAll(src, "precision mediump int;", "precision highp int;");
  if (const char* fp = std::getenv("NXGL_FORCE_PRECISION")) {  // A/B: highp|lowp no lugar do mediump do tradutor
    ReplaceAll(src, "precision mediump float;", std::string("precision ") + fp + " float;");
  }
  out.source = std::move(src);
  out.ok = true;
  return out;
}

}  // namespace nier::render::vk
