// nier_spv_corpus: gera no PC os .spv que o jogo geraria para os programas de quadros gravados, com a MESMA chave
// (Fnv da fonte convertida), pelo próprio código do renderizador. Um processo por quadro: o dump usa estado global.
// Uso: NXGL_SPIRV_CACHE=<saída> NXGL_SHADER_OVERRIDE=<shaders> nier_spv_corpus quadro.bin
// Saída de texto: uma linha por programa (vs ps chaves). O .spv sai porque o link o grava; nada é desenhado para ver.
#ifndef NIER_RENDERER_TEST_SOURCE
#define NIER_RENDERER_TEST_SOURCE "../render/renderer.cpp"
#endif
#include NIER_RENDERER_TEST_SOURCE
#include <sys/mman.h>
#include <unistd.h>
int main(int argc, char** argv) {
  using namespace nier::render;
  if (argc < 2) { std::fprintf(stderr, "uso: nier_spv_corpus quadro.bin\n"); return 2; }
  void* mem = mmap(nullptr, 0x20000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (mem == MAP_FAILED) return 1;
  g_mem.physicalBase = static_cast<uint8_t*>(mem);
  if (!CreatePbuffer() || !eglMakeCurrent(g_eglDisplay, g_eglSurface, g_eglSurface, g_eglContext)) { std::fprintf(stderr, "EGL falhou\n"); return 2; }
  Frame frame;
  if (!LoadFrameDump(argv[1], frame)) { std::fprintf(stderr, "dump ilegível: %s\n", argv[1]); return 3; }
  RenderInitGl();
  // Alguns programas só aparecem depois do 1º quadro (sombra alternada, agrupamento, programa adiado).
  for (int k = 0; k < 8; ++k) {
    ReplayFrameCore(frame);
    for (auto& [key, t] : g_targets) if (t.clearedFrame == g_frames.load()) DiscardDepth(t.fbo, t.depth);
    PresentToWindow(); InvalidateGl(); g_depthKeep.clear();
    ++g_frames;
  }
  glFinish();  // LEVE_OK: fora do jogo
  size_t ok = 0;
  for (auto& [key, p] : g_programs) if (p.id) ++ok;
  std::printf("%s programas %zu ligados %zu\n", argv[1], g_programs.size(), ok);
  std::fflush(nullptr);
  _exit(g_programs.size() && ok == g_programs.size() ? 0 : 4);
}
