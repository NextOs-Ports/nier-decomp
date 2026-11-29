// nier_replay_bench (C1-K1): reproduz em laço UM quadro gravado com NIER_FRAME_DUMP=<dir> pelo jogo e mede, por modo
// do A/B (os mesmos g_abMode do renderizador), parede, CPU desta thread e GPU (glFinish por quadro, só no banco).
// Uso: nier_replay_bench <dir>/frame.bin   [NIER_BENCH_MODES=0,9,10,...] [NIER_BENCH_SECONDS=8]
// Sem o jogo e sem o runtime: o mesmo código de replay (ReplayFrameCore) do renderizador, incluído aqui.
#ifndef NIER_RENDERER_TEST_SOURCE
#define NIER_RENDERER_TEST_SOURCE "../render/renderer.cpp"
#endif
#include NIER_RENDERER_TEST_SOURCE
#include <sys/mman.h>
int main(int argc, char** argv) {
  using namespace nier::render;
  const char* path = argc > 1 ? argv[1] : "frame.bin";
  void* mem = mmap(nullptr, 0x20000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (mem == MAP_FAILED) { std::fprintf(stderr, "[nier-bench] mmap falhou\n"); return 1; }
  g_mem.physicalBase = static_cast<uint8_t*>(mem);
  if (!CreatePbuffer() || !eglMakeCurrent(g_eglDisplay, g_eglSurface, g_eglSurface, g_eglContext)) { std::fprintf(stderr, "[nier-bench] EGL falhou\n"); return 2; }
  Frame frame;
  if (!LoadFrameDump(path, frame)) { std::fprintf(stderr, "[nier-bench] dump ilegível: %s\n", path); return 3; }
  RenderInitGl();
  std::vector<int> modes;
  if (const char* m = std::getenv("NIER_BENCH_MODES")) { for (const char* p = m; *p;) { modes.push_back(std::atoi(p)); while (*p && *p != ',') ++p; if (*p) ++p; } }
  else for (int k = 0; k < 17; ++k) modes.push_back(k);
  modes.push_back(0);  // base de novo no fim: deriva/aquecimento
  const double seconds = std::getenv("NIER_BENCH_SECONDS") ? std::atof(std::getenv("NIER_BENCH_SECONDS")) : 8.0;
  auto cpuNow = [] { timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); return double(ts.tv_sec) * 1e3 + ts.tv_nsec / 1e6; };
  auto one = [&] {
    ReplayFrameCore(frame);
    for (auto& [k, t] : g_targets) if (t.clearedFrame == g_frames.load()) DiscardDepth(t.fbo, t.depth);
    PresentToWindow(); InvalidateGl(); g_depthKeep.clear();
    ++g_frames;
    if (g_frames.load() % 60 == 0) { TrimBufferObjects(); TrimClusters(); }
  };
  if (std::getenv("NIER_BENCH_PREFETCH")) {  // entrega as texturas do quadro à thread auxiliar e espera: prova de igualdade e do custo na thread de desenho
    size_t asked = 0; auto t0 = Clock::now();
    for (const auto& c : frame.cmds) if (c.kind == Kind::Draw && c.ps) for (uint32_t m = c.ps->textureMask; m; m &= m - 1) {
      const uint8_t* f = Field(frame.blob.data() + c.state, kFetchConstants + 24 * std::countr_zero(m));
      const auto t = nier::xenos::DecodeFetch(f);
      if ((BE32(f) & 3) == 2 && PrefetchFormat(t)) { Prefetch().Ask(t); ++asked; }
    }
    Prefetch().Drain();
    std::fprintf(stderr, "[nier-bench] prefetch: %zu pedidos, auxiliar %.1f ms\n", asked, Ms(t0, Clock::now()));
  }
  one(); glFinish();
  std::fprintf(stderr, "[nier-bench] 1º quadro: texturas %.1f ms (hash %.1f decod %.1f envio %.1f)", g_textureMs, g_sigMs, g_decodeMs, g_uploadMs);
  if (PrefetchOn()) std::fprintf(stderr, "; usadas %llu mudadas %llu sem tempo %llu", (unsigned long long)Prefetch().used, (unsigned long long)Prefetch().stale, (unsigned long long)Prefetch().inlineDone);
  std::fprintf(stderr, "\n");
  for (int k = 0; k < 40; ++k) { one(); glFinish(); }  // LEVE_OK: banco de medição fora do jogo; aquece shaders/texturas/agrupamentos
  if (std::getenv("NIER_BENCH_NEAR")) {  // por VS: vértices únicos se cada atributo fosse ignorado ou quantizado
    struct Row { uint64_t used = 0, exact = 0, pos = 0; uint64_t q[4]{}; std::map<int, uint64_t> without; std::string fmt; };
    std::map<uint32_t, Row> rows; std::set<uint64_t> seenMesh;
    for (const auto& c : frame.cmds) {
      if (c.kind != Kind::Draw || c.up || !c.indexData || c.vertexCount < 64) continue;
      uint64_t mk = c.indexData->serial; for (uint32_t i = 0; i < c.inputCount; ++i) mk = (mk ^ (c.vertexData[i] ? c.vertexData[i]->serial : 0)) * 1099511628211ull;
      if (!seenMesh.insert(mk).second) continue;
      const uint16_t* ix = reinterpret_cast<const uint16_t*>(c.indexData->bytes.data());
      std::vector<char> seen(c.vertexCount); std::vector<uint32_t> vs;
      for (uint32_t k = 0; k < c.indexCount; ++k) if (ix[k] < c.vertexCount && !seen[ix[k]]) { seen[ix[k]] = 1; vs.push_back(ix[k]); }
      std::vector<std::vector<float>> f(c.inputCount); bool ok = true;
      for (uint32_t i = 0; i < c.inputCount; ++i) { f[i].resize(size_t(c.vertexCount) * 4); if (!c.vertexData[i] || !buffers::ConvertInput(c.vertexData[i]->input, c.vertexData[i]->raw.data(), c.vertexData[i]->endian, 0, c.vertexCount, f[i].data())) ok = false; }
      if (!ok) continue;
      Row& r = rows[uint32_t(c.vs->key >> 40)]; r.used += vs.size();
      if (r.fmt.empty()) for (const auto& in : c.vs->inputs) r.fmt += "f" + std::to_string(in.format) + (in.isSigned ? "s" : "") + " ";
      auto count = [&](int skip, float q) { std::set<std::string> u; for (uint32_t v : vs) { std::string k; for (uint32_t i = 0; i < c.inputCount; ++i) { if (int(i) == skip) continue; for (int a = 0; a < 4; ++a) { float x = f[i][size_t(v) * 4 + size_t(a)]; if (q > 0 && i) x = std::round(x * q) / q; x += 0.0f; k.append(reinterpret_cast<char*>(&x), 4); } } u.insert(k); } return u.size(); };
      r.exact += count(-1, 0); r.q[0] += count(-1, 1024); r.q[1] += count(-1, 128); r.q[2] += count(-1, 16);
      for (uint32_t i = 1; i < c.inputCount; ++i) r.without[int(i)] += count(int(i), 0);
    }
    for (auto& [k, r] : rows) if (r.used > 5000) { std::fprintf(stderr, "[nier-perto] vs %06X usados %llu exatos %llu q1024 %llu q128 %llu q16 %llu | %s| sem:", k, (unsigned long long)r.used, (unsigned long long)r.exact, (unsigned long long)r.q[0], (unsigned long long)r.q[1], (unsigned long long)r.q[2], r.fmt.c_str()); for (auto& [i, n] : r.without) std::fprintf(stderr, " a%d:%llu", i, (unsigned long long)n); std::fprintf(stderr, "\n"); }
  }
  if (const char* out = std::getenv("NIER_BENCH_MVP")) {  // VS por MVP reconhecida ou não
    std::map<const GuestShader*, std::array<uint64_t, 2>> by;
    for (const auto& c : frame.cmds) if (c.kind == Kind::Draw && !c.up) { auto& b = by[c.vs]; ++b[0]; b[1] += c.indexCount; }
    for (auto& [v, b] : by) { const auto& k = CullInfoFor(*v); std::fprintf(stderr, "[nier-mvp] vs %016llX %s desenhos %llu idx %llu linhas %d %d %d %d pos %d tex %X rel %d\n", (unsigned long long)v->key, k.ok ? "ok " : "NAO", (unsigned long long)b[0], (unsigned long long)b[1], k.row[0], k.row[1], k.row[2], k.row[3], k.posInput, v->textureMask, int(v->relativeConstants));
      if (!k.ok) { std::string n = std::string(out) + "/" + std::to_string(v->key >> 40) + ".glsl"; if (FILE* f = std::fopen(n.c_str(), "w")) { std::fputs(v->source.c_str(), f); std::fclose(f); } } }
  }
  if (std::getenv("NIER_BENCH_USE")) {  // quem lê cada destino de Resolve
    for (size_t i = 0; i < frame.cmds.size(); ++i) {
      const auto& r = frame.cmds[i];
      if (r.kind != Kind::Resolve || r.fetch == SIZE_MAX) continue;
      auto d = nier::xenos::DecodeFetch(frame.blob.data() + r.fetch);
      size_t before = 0, after = 0; uint64_t ps = 0; std::set<uint64_t> pss;
      for (size_t j = 0; j < frame.cmds.size(); ++j) {
        const auto& c = frame.cmds[j];
        if (c.kind != Kind::Draw) continue;
        for (int t = 0; t < 32; ++t) if ((c.ps->textureMask | c.vs->textureMask) & (1u << t)) {
          auto f = nier::xenos::DecodeFetch(Field(frame.blob.data() + c.state, kFetchConstants + 24 * t));
          if (!i && (j % 60) == 5) std::fprintf(stderr, "[nier-uso] desenho %zu ps %016llX mascara %X t%d base %08X %ux%u fmt %u\n", j, (unsigned long long)c.ps->key, c.ps->textureMask, t, f.base, f.width, f.height, unsigned(f.format));
          if (TexKey(f) >> 32 == TexKey(d) >> 32) { (j < i ? before : after)++; pss.insert(c.ps->key); }
        }
      }
      for (auto k : pss) ps = k;
      std::fprintf(stderr, "[nier-uso] comando %zu resolve base %08X %ux%u fmt %u flags %X nivel %u: lido antes %zu depois %zu por %zu PS (%016llX)\n", i, d.base, d.width, d.height, unsigned(d.format), r.flags, unsigned(r.level), before, after, pss.size(), (unsigned long long)ps);
    }
  }
  if (std::getenv("NIER_BENCH_WELD")) {  // vértices iguais byte a byte nos atributos usados, por desenho
    uint64_t total = 0, used = 0, uniq = 0, uniqPos = 0, indices = 0, acmrOld = 0, acmrNew = 0, uniq3 = 0; std::map<uint32_t, std::array<uint64_t, 4>> by;
    for (const auto& c : frame.cmds) {
      if (c.kind != Kind::Draw || c.up || !c.indexData) continue;
      const uint16_t* ix = reinterpret_cast<const uint16_t*>(c.indexData->bytes.data());
      std::vector<uint32_t> list;
      if (c.mode == GL_TRIANGLE_STRIP) for (uint32_t k = 2; k < c.indexCount; ++k) { uint32_t a = ix[k-2], b = ix[k-1], d = ix[k]; if (a != b && b != d && a != d) { list.push_back(a); list.push_back(b); list.push_back(d); } }
      else list.assign(ix, ix + c.indexCount);
      std::vector<std::string> row(c.vertexCount); std::vector<char> seen(c.vertexCount); std::set<std::string> u, up; uint64_t us = 0;
      for (uint32_t v : list) { if (v >= c.vertexCount || seen[v]) continue; seen[v] = 1; ++us; std::string k; for (uint32_t i = 0; i < c.inputCount; ++i) if (c.vertexData[i]) { size_t e = c.vertexData[i]->layout.bytes; k.append(reinterpret_cast<const char*>(c.vertexData[i]->bytes.data()) + size_t(v) * e, e); if (!i) up.insert(k); } u.insert(k); }
      total += c.vertexCount; used += us; uniq += u.size(); uniqPos += up.size(); indices += list.size();
      auto& b = by[uint32_t(c.vs->key >> 40)]; b[0] += list.size(); b[1] += us; b[2] += u.size(); b[3] += up.size();
      if (list.size() && us) { auto st = meshopt_analyzeVertexCache(list.data(), list.size(), c.vertexCount, 32, 32, 32); acmrOld += st.vertices_transformed; }
    }
    std::fprintf(stderr, "[nier-solda] índices %llu faixa %llu usados %llu únicos %llu posições %llu; transformados com cache de 32: %llu\n", (unsigned long long)indices, (unsigned long long)total, (unsigned long long)used, (unsigned long long)uniq, (unsigned long long)uniqPos, (unsigned long long)acmrOld);
    for (auto& [k, b] : by) std::fprintf(stderr, "[nier-solda]  vs %06X idx %llu usados %llu únicos %llu pos %llu\n", k, (unsigned long long)b[0], (unsigned long long)b[1], (unsigned long long)b[2], (unsigned long long)b[3]);
    (void)acmrNew; (void)uniq3;
  }
  if (const char* ppm = std::getenv("NIER_BENCH_PPM")) {  // imagem do quadro reproduzido (conferência)
    int width = 1280, height = 720;
#ifdef NIER_RENDER_VULKAN
    nxgl::PresentSize(width, height);
#else
    eglQuerySurface(g_eglDisplay, g_eglSurface, EGL_WIDTH, &width);
    eglQuerySurface(g_eglDisplay, g_eglSurface, EGL_HEIGHT, &height);
#endif
    std::vector<uint8_t> px(size_t(width) * height * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    if (FILE* o = std::fopen(ppm, "wb")) {
      std::fprintf(o, "P6\n%d %d\n255\n", width, height);
      for (int y = height - 1; y >= 0; --y)
        for (int x = 0; x < width; ++x) std::fwrite(&px[(size_t(y) * width + x) * 4], 1, 3, o);
      std::fclose(o);
    }
    InvalidateGl();
  }
  for (int mode : modes) {
    g_abMode = mode;
    for (int k = 0; k < 3; ++k) { one(); glFinish(); }  // LEVE_OK: banco
    int frames = 0; double cpu0 = cpuNow(), cpuSum = 0, gpuSum = 0;
    auto t0 = Clock::now();
    while (std::chrono::duration<double>(Clock::now() - t0).count() < seconds) {
      double c0 = cpuNow(); auto w0 = Clock::now();
      one();
      double c1 = cpuNow(); auto w1 = Clock::now();
      // NIER_BENCH_VAZAO=1: sem glFinish por quadro (CPU e GPU em paralelo, como no jogo): mede a vazão
      static const bool vazao = std::getenv("NIER_BENCH_VAZAO") != nullptr;
      if (!vazao) glFinish();  // LEVE_OK: banco — espera da GPU por quadro
      auto w2 = Clock::now();
      cpuSum += c1 - c0; gpuSum += std::chrono::duration<double, std::milli>(w2 - w1).count(); ++frames;
      (void)w0;
    }
    double wall = std::chrono::duration<double, std::milli>(Clock::now() - t0).count() / std::max(frames, 1);
    std::fprintf(stderr, "[nier-bench] LOD por quadro: %.0f desenhos, índices %.0f -> %.0f, chamadas %.0f, malhas %zu; recusas %llu %llu %llu %llu %llu %llu %llu\n", g_clDraws / double(frames + 3), g_clIdxIn / double(frames + 3), g_clIdxOut / double(frames + 3), g_clCalls / double(frames + 3), g_clusters.size(), (unsigned long long)g_clWhy[0] / (frames + 3), (unsigned long long)g_clWhy[1] / (frames + 3), (unsigned long long)g_clWhy[2] / (frames + 3), (unsigned long long)g_clWhy[3] / (frames + 3), (unsigned long long)g_clWhy[4] / (frames + 3), (unsigned long long)g_clWhy[5] / (frames + 3), (unsigned long long)g_clWhy[6] / (frames + 3));
    g_clDraws = g_clIdxIn = g_clIdxOut = g_clCalls = 0; for (auto& w : g_clWhy) w = 0;
    std::fprintf(stderr, "[nier-bench] modo %2d %-24s %4d quadros: %.1f ms/quadro (CPU do replay %.1f, espera da GPU no fim %.1f) => %.1f quadros/s; CPU total da thread %.1f\n",
                 mode, kAbNames[mode], frames, wall, cpuSum / std::max(frames, 1), gpuSum / std::max(frames, 1), 1000.0 / wall, (cpuNow() - cpu0) / std::max(frames, 1));
  }
  return 0;
}
