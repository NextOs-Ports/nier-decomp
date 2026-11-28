// Ferramenta de PC: converte um diretório de shaders do tradutor (*_vs.glsl / *_ps.glsl) e grava o GLSL de Vulkan
// ao lado (<saida>/<nome>.vert|.frag) para conferir com o glslangValidator -V.
// Uso: nier_essl_vk_check <dir_entrada> <dir_saida>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "essl_vk.h"

int main(int argc, char** argv) {
  if (argc != 3) { std::fprintf(stderr, "uso: %s <dir_entrada> <dir_saida>\n", argv[0]); return 2; }
  namespace fs = std::filesystem;
  fs::create_directories(argv[2]);
  int ok = 0, bad = 0;
  for (const auto& e : fs::directory_iterator(argv[1])) {
    std::string name = e.path().filename().string();
    bool vs = name.size() > 8 && name.compare(name.size() - 8, 8, "_vs.glsl") == 0;
    bool ps = name.size() > 8 && name.compare(name.size() - 8, 8, "_ps.glsl") == 0;
    if (!vs && !ps) continue;
    std::ifstream f(e.path());
    std::stringstream ss; ss << f.rdbuf();
    auto c = nier::render::vk::ConvertEssl(ss.str(), vs ? nier::render::vk::Stage::Vertex : nier::render::vk::Stage::Fragment);
    if (!c.ok) { ++bad; std::fprintf(stderr, "%s: %s\n", name.c_str(), c.error.c_str()); continue; }
    std::ofstream o(fs::path(argv[2]) / (name.substr(0, name.size() - 5) + (vs ? ".vert" : ".frag")));
    o << c.source;
    ++ok;
  }
  std::printf("convertidos %d, recusados %d\n", ok, bad);
  return bad ? 1 : 0;
}
