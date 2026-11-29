// nierverify — prova de equivalência das funções reconstruídas do NieR.
//
// Para cada função registrada, executa a original traduzida (`__imp__sub_X`) e a
// reconstruída (`decomp_sub_X`) a partir do MESMO estado inicial aleatório e compara:
//   - registradores que a ABI do Xbox 360 preserva ou devolve (r1, r2, r13-r31,
//     f14-f31, r3, f1);
//   - toda a memória tocada: imagem do jogo (páginas sujas por proteção de escrita),
//     área de dados de teste, área do r13 e a pilha acima do r1 de entrada;
//   - falha de acesso: as duas falham ou nenhuma falha.
// Funções chamadas por ambas executam o mesmo código traduzido, então o oráculo é exato.
#include <rex/ppc.h>
#include <rex/ppc/context.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <time.h>
#ifdef __aarch64__
#include <cfenv>
#else
#include <xmmintrin.h>
#endif
#include <unistd.h>
#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

extern PPCFuncMapping PPCFuncMappings[];

namespace nierverify {
struct Entry { const char* name; uint32_t addr; PPCFunc* orig; PPCFunc* decomp; const char* spec; const char* file; };
std::vector<Entry>& registry() { static std::vector<Entry> r; return r; }
int add(const char* n, uint32_t a, PPCFunc* o, PPCFunc* d, const char* s, const char* f) {
  registry().push_back({n, a, o, d, s, f}); return 0;
}
}  // namespace nierverify

namespace {
constexpr uint64_t kImageBase = 0x82000000ull, kImageSize = 0x4090000ull;
constexpr uint64_t kCodeBase = 0x82100000ull, kCodeSize = 0x52AA08ull, kThunk = 0x10000ull;
constexpr uint32_t kScratch = 0x40000000u, kScratchSize = 1u << 19;
constexpr uint32_t kTls = 0x50000000u, kTlsSize = 1u << 14;
constexpr uint32_t kStack = 0x70000000u, kStackSize = 1u << 16;
constexpr uint32_t kSp = kStack + kStackSize - 0x4000u;
constexpr size_t kPage = 4096;

uint8_t* g_base;

// Chamadas virtuais/indiretas: endereços falsos na reserva de thunks do ReXGlue
// apontam para um stub do host que registra destino e argumentos e devolve um valor
// determinístico. Assim a função testada pode chamar métodos de objetos de teste.
constexpr uint32_t kFakeFn = 0x82100000u + 0x52AA08u + 0x100u;  // dentro da reserva de thunks
constexpr int kFakeCount = 64;
struct Call { uint32_t target; uint64_t r[8]; uint64_t f[4]; uint64_t descriptor; };
std::vector<Call> g_calls;
int g_callargs = 6;
bool g_callret_ptr = false;
bool g_resample_source = false;
bool g_range_callback = false;
bool g_factory_fixture = false, g_voice_matrix = false, g_gain_packet = false, g_stream_fixture = false, g_bone_fixture = false;

// nan=payload: a reconstrução pode devolver NaN com sinal/carga diferentes (o compilador
// escolhe qual NaN propaga numa multiplicação); só vale para floats de 32 bits alinhados.
bool g_nan_payload_ok = false;
inline bool is_nan32(uint32_t be) { const uint32_t v = __builtin_bswap32(be); return (v & 0x7F800000u) == 0x7F800000u && (v & 0x007FFFFFu); }   // callret=ptr: destinos falsos devolvem ponteiro válido (alocadores)
std::vector<uint8_t> g_pristine;           // imagem original
std::vector<uint8_t> g_dirty;              // páginas da imagem tocadas
sigjmp_buf g_jmp; volatile int g_armed; volatile uintptr_t g_fault_addr;

void on_segv(int, siginfo_t* si, void*) {
  uintptr_t a = (uintptr_t)si->si_addr;
  uintptr_t lo = (uintptr_t)g_base + kImageBase, hi = lo + kImageSize;
  if (a >= lo && a < hi) {
    size_t pg = (a - lo) / kPage;
    if (!g_dirty[pg]) {   // primeira escrita na página: liberar e marcar
      g_dirty[pg] = 1;
      mprotect((void*)(lo + pg * kPage), kPage, PROT_READ | PROT_WRITE);
      return;
    }
  }
  g_fault_addr = a;
  if (g_armed) siglongjmp(g_jmp, 1);
  char msg[160];
  int n = snprintf(msg, sizeof msg, "falha fora da execução: sinal %d host %p (on_segv%+ld) guest 0x%llx armed=%d\n", si->si_signo, si->si_addr,
                   (long)((uintptr_t)si->si_addr - (uintptr_t)&on_segv), (unsigned long long)(a - (uintptr_t)g_base), (int)g_armed);
  write(2, msg, n);
  _exit(99);
}

void fake_call(PPCContext& ctx, uint8_t* base, uint32_t target) {
  Call c{target, {}, {}};
  PPCRegister* g[] = {&ctx.r3,&ctx.r4,&ctx.r5,&ctx.r6,&ctx.r7,&ctx.r8,&ctx.r9,&ctx.r10};
  PPCRegister* f[] = {&ctx.f1,&ctx.f2,&ctx.f3,&ctx.f4};
  for (int i = 0; i < 8; ++i) c.r[i] = g[i]->u32;
  for (int i = 0; i < 4; ++i) c.f[i] = f[i]->u64;
  uint64_t h = 0x9E3779B97F4A7C15ull * (c.target + 1);
  for (int i = 0; i < g_callargs; ++i) h = (h ^ c.r[i]) * 0x100000001B3ull;
  if (g_range_callback) std::memcpy(&c.descriptor, base + ctx.r5.u32, sizeof(c.descriptor));
  if (g_resample_source) {
    const uint32_t descriptor = ctx.r4.u32;
    const uint32_t object = ctx.r3.u32;
    const unsigned channels = base[object + 4], count = base[object + 5];
    auto put = [&](uint32_t addr, uint32_t word) {
      word = __builtin_bswap32(word);
      std::memcpy(base + addr, &word, 4);
    };
    put(descriptor + 68, channels);
    put(descriptor + 72, count);
    for (unsigned ch = 0; ch < channels; ++ch) {
      uint32_t address;
      std::memcpy(&address, base + descriptor + 4*ch, 4);
      base[descriptor + 80 + ch] = (base[object + 6] >> ch) & 1;
      std::memcpy(base + __builtin_bswap32(address), base + kScratch + 0x20000 + 516*ch, 516);
    }
  }
  if (g_voice_matrix) {
    const uint32_t packet = ctx.r4.u32;
    auto put = [&](uint32_t addr, uint32_t word) {
      word = __builtin_bswap32(word);
      std::memcpy(base + addr, &word, sizeof(word));
    };
    const unsigned channels = base[kScratch + 0x5400], samples = base[kScratch + 0x5401];
    put(packet + 64, channels);
    put(packet + 68, base[kScratch + 0x5402] ? channels : 0);
    for (unsigned ch = 0; ch < channels; ++ch) {
      uint32_t dst;
      std::memcpy(&dst, base + packet + 4*ch, 4);
      std::memcpy(base + __builtin_bswap32(dst), base + kScratch + 0x20000 + 516*ch, samples*4);
      base[packet + 80 + ch] = (base[kScratch + 0x5403] >> ch) & 1;
    }
  }
  if (g_gain_packet) {
    const uint32_t packet = ctx.r4.u32;
    const unsigned channels = base[kScratch+0x5400];
    const uint32_t be = __builtin_bswap32(channels);
    std::memcpy(base+packet+68,&be,4);
    for (unsigned ch=0; ch<channels; ++ch) {
      base[packet+80+ch] = (base[kScratch+0x5403] >> ch) & 1;
      uint32_t address;
      std::memcpy(&address,base+packet+ch*4,4);
      if (address) std::memcpy(base+__builtin_bswap32(address),base+kScratch+0x20000+ch*516,512);
    }
  }
  if (g_stream_fixture && ctx.r3.u32 >= kScratch && ctx.r3.u32 < kScratch + 8*64) {
    auto read = [&](uint32_t address) {
      uint32_t value;
      std::memcpy(&value,base+address,4);
      return __builtin_bswap32(value);
    };
    auto put = [&](uint32_t address,uint32_t value) {
      value=__builtin_bswap32(value); std::memcpy(base+address,&value,4);
    };
    const unsigned ring=(ctx.r3.u32-kScratch)/64;
    const unsigned method=((target-kFakeFn)/4-ring)&63;
    const uint32_t cursor=kScratch+0x5600+16*ring;
    if (method==2) {
      const uint32_t span=ctx.r6.u32;
      put(span,read(cursor)); put(span+4,read(cursor+4));
      c.descriptor=(uint64_t(ctx.r5.u32)<<32)|span;
    } else if (method==3 || method==4) {
      const uint32_t span=ctx.r5.u32, size=read(span+4);
      c.descriptor=(uint64_t(read(span))<<32)|size;
      if (method==4) {
        put(cursor,read(cursor)+size); put(cursor+4,read(cursor+4)-size);
      }
    }
    g_calls.push_back(c);
    ctx.r3.u64=method==5 ? read(cursor+4) : 0;
    return;
  }
  g_calls.push_back(c);
  ctx.r3.u64 = (h >> 7) & ((h & 1) ? 0xFFFFFFFFull : 0x3ull);   // ora booleano, ora valor cheio
  if (g_factory_fixture && c.r[0] == 0x85AE78A0) {
    ctx.r3.u64 = base[kScratch+0x5400] ? kScratch + 0x30000 : 0;
  } else if (g_callret_ptr) ctx.r3.u64 = kScratch + 0x8000 + (uint32_t)((h >> 9) % (kScratchSize - 0x10000)) / 16 * 16;
  ctx.f1.f64 = (double)(int64_t)(h % 2001) / 8.0 - 125.0;
}

// Um stub por destino falso: o código gerado com registradores locais não deixa o alvo em ctx.ctr.
template <int I> void fake_target(PPCContext& ctx, uint8_t* base) { fake_call(ctx, base, kFakeFn + 4 * I); }
template <int... I> void install_fakes(uint8_t* table, std::integer_sequence<int, I...>) {
  ((*(PPCFunc**)(table + (kFakeFn + 4 * I - kCodeBase) * 2) = fake_target<I>), ...);
}

// Limite de tempo por execução (laço sem fim com memória aleatória): conta como falha.
void on_alarm(int) {
  g_fault_addr = (uintptr_t)g_base;   // endereço guest 0 marca estouro de tempo (1 = exit, 2 = abort)
  if (g_armed) siglongjmp(g_jmp, 1);
}

void map_rw(uint64_t guest, uint64_t size) {
  if (mprotect(g_base + guest, size, PROT_READ | PROT_WRITE)) { perror("mprotect"); exit(2); }
}

// Relógio monotônico em ns para a medição de tempo (só a chamada da função).
inline uint64_t now_ns() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
uint64_t g_last_ns;   // duração da última chamada em run()
uint64_t g_tick;      // relógio do console (mftb) determinístico, ver QueryGuestTickCount

struct State {
  PPCContext ctx;
  std::vector<uint8_t> scratch, tls, stack;
  std::map<size_t, std::vector<uint8_t>> image_pages;  // página -> conteúdo
  bool faulted = false; uintptr_t fault = 0;
  std::vector<Call> calls;
};

// Na medição de tempo, as páginas sujas voltam ao conteúdo original mas ficam
// graváveis: a primeira escrita não paga o sinal de proteção (~4 µs), que não é
// custo da função e distorceria a comparação.
bool g_keep_rw = false;
void image_reset() {
  for (size_t pg = 0; pg < g_dirty.size(); ++pg)
    if (g_dirty[pg]) {
      std::memcpy(g_base + kImageBase + pg * kPage, g_pristine.data() + pg * kPage, kPage);
      if (!g_keep_rw) g_dirty[pg] = 0;
    }
  if (!g_keep_rw) mprotect(g_base + kImageBase, kImageSize, PROT_READ);
}

void load_inputs(const std::vector<uint8_t>& s, const std::vector<uint8_t>& t, const std::vector<uint8_t>& st) {
  std::memcpy(g_base + kScratch, s.data(), s.size());
  std::memcpy(g_base + kTls, t.data(), t.size());
  std::memcpy(g_base + kStack, st.data(), st.size());
}

State run(PPCFunc* fn, const PPCContext& in, const std::vector<uint8_t>& s,
          const std::vector<uint8_t>& t, const std::vector<uint8_t>& st) {
  image_reset();
  load_inputs(s, t, st);
  g_calls.clear();
  g_tick = 0x1234567ull;
  State out;
  static PPCContext ctx;          // fora da pilha: sobrevive ao siglongjmp
  ctx = in;
  // Código do guest pode destravar exceções de ponto flutuante no MXCSR (fpscr); restaurar
  // depois, senão a próxima divisão do próprio comparador levanta SIGFPE desarmado.
#ifdef __aarch64__
  std::fenv_t savedFp{};
  std::fegetenv(&savedFp);
#else
  const unsigned csr = _mm_getcsr();
#endif
  g_armed = 1;
  struct itimerval tv{}; tv.it_value.tv_usec = 100000;   // 100 ms
  setitimer(ITIMER_REAL, &tv, nullptr);
  if (sigsetjmp(g_jmp, 1) == 0) {
    if (g_bone_fixture) {
      const uint32_t matrices=__builtin_bswap32(kScratch+0x20000);
      std::memcpy(g_base+0x84841594,&matrices,4);
    }
    if (g_factory_fixture) {
      // Provide the allocator service and the current allocation context of a live game.
      uint32_t vt = __builtin_bswap32(kScratch + 0x1000);
      uint32_t holder = __builtin_bswap32(kScratch + 0x5500);
      std::memcpy(g_base + 0x85AE78A0, &vt, 4);
      std::memcpy(g_base + 0x84694CB4, &holder, 4);
      g_base[0x826908A4] = 0;
    }
    const uint64_t t0 = now_ns();
    fn(ctx, g_base);
    g_last_ns = now_ns() - t0;
  } else {
    g_last_ns = 0;
    out.faulted = true; out.fault = g_fault_addr - (uintptr_t)g_base;
  }
  g_armed = 0;
#ifdef __aarch64__
  std::fesetenv(&savedFp);
#else
  _mm_setcsr(csr);
#endif
  struct itimerval off{}; setitimer(ITIMER_REAL, &off, nullptr);
  out.ctx = ctx;
  out.calls = g_calls;
  out.scratch.assign(g_base + kScratch, g_base + kScratch + kScratchSize);
  out.tls.assign(g_base + kTls, g_base + kTls + kTlsSize);
  out.stack.assign(g_base + kStack, g_base + kStack + kStackSize);
  for (size_t pg = 0; pg < g_dirty.size(); ++pg)
    if (g_dirty[pg]) out.image_pages[pg].assign(g_base + kImageBase + pg * kPage,
                                                g_base + kImageBase + (pg + 1) * kPage);
  return out;
}

// ---- geração de entradas -------------------------------------------------
struct Arg { std::string kind; uint64_t lo = 0, hi = 0; };
std::map<std::string, Arg> parse_spec(const char* spec) {
  std::map<std::string, Arg> m;
  std::string s = spec ? spec : "";
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && s[i] == ' ') ++i;
    size_t j = s.find(' ', i); if (j == std::string::npos) j = s.size();
    std::string tok = s.substr(i, j - i); i = j;
    size_t eq = tok.find('='); if (eq == std::string::npos) continue;
    Arg a; std::string v = tok.substr(eq + 1);
    size_t c = v.find(':');
    a.kind = v.substr(0, c);
    if (!a.kind.empty() && isdigit((unsigned char)a.kind[0])) { a.lo = a.hi = strtoull(a.kind.c_str(), nullptr, 0); a.kind = "num"; }
    if (c != std::string::npos) {
      std::string r = v.substr(c + 1); size_t d = r.find("..");
      a.lo = strtoull(r.substr(0, d).c_str(), nullptr, 0);
      a.hi = d == std::string::npos ? a.lo : strtoull(r.substr(d + 2).c_str(), nullptr, 0);
    }
    m[tok.substr(0, eq)] = a;
  }
  return m;
}

PPCRegister* gpr(PPCContext& c, int n) {
  PPCRegister* t[] = {&c.r0,&c.r1,&c.r2,&c.r3,&c.r4,&c.r5,&c.r6,&c.r7,&c.r8,&c.r9,&c.r10,&c.r11,&c.r12,&c.r13,&c.r14,&c.r15,
                      &c.r16,&c.r17,&c.r18,&c.r19,&c.r20,&c.r21,&c.r22,&c.r23,&c.r24,&c.r25,&c.r26,&c.r27,&c.r28,&c.r29,&c.r30,&c.r31};
  return t[n];
}
PPCRegister* fpr(PPCContext& c, int n) {
  PPCRegister* t[] = {&c.f0,&c.f1,&c.f2,&c.f3,&c.f4,&c.f5,&c.f6,&c.f7,&c.f8,&c.f9,&c.f10,&c.f11,&c.f12,&c.f13,&c.f14,&c.f15,
                      &c.f16,&c.f17,&c.f18,&c.f19,&c.f20,&c.f21,&c.f22,&c.f23,&c.f24,&c.f25,&c.f26,&c.f27,&c.f28,&c.f29,&c.f30,&c.f31};
  return t[n];
}

uint32_t scratch_ptr(std::mt19937_64& rng, uint32_t align) {
  uint32_t off = (uint32_t)(rng() % (kScratchSize - 0x10000)) & ~(align - 1);
  return kScratch + 0x8000 + off;
}

uint64_t gen_value(const Arg& a, std::mt19937_64& rng, bool& is_float, double& fv) {
  is_float = false;
  if (a.kind == "ptr")   return scratch_ptr(rng, a.lo ? (uint32_t)a.lo : 4);
  if (a.kind == "obj")   return kScratch + (uint32_t)(rng() % 64) * 64;
  if (a.kind == "bptr")  return scratch_ptr(rng, 1);
  if (a.kind == "int")   return (uint32_t)rng();
  if (a.kind == "u8")    return rng() & 0xFF;
  if (a.kind == "u16")   return rng() & 0xFFFF;
  if (a.kind == "range") {
    if (a.hi >= a.lo) return a.lo + rng() % (a.hi - a.lo + 1);
    // faixa que atravessa o zero (ex.: 0xFFFFFFFF..8): inteiros de 32 bits com sinal
    const int64_t lo = (int32_t)(uint32_t)a.lo, hi = (int32_t)(uint32_t)a.hi;
    return (uint32_t)(int32_t)(lo + (int64_t)(rng() % (uint64_t)(hi - lo + 1)));
  }
  if (a.kind == "const") return a.lo;
  if (a.kind == "image") return a.lo + ((rng() % ((a.hi - a.lo) / 4 + 1)) * 4);
  if (a.kind == "f" || a.kind == "f32") {
    is_float = true;
    std::uniform_real_distribution<double> d(a.lo ? -(double)a.lo : -1000.0, a.hi ? (double)a.hi : 1000.0);
    fv = d(rng);
    // 1 em 16 tentativas: valor especial (NaN, infinitos, zero negativo) para provar
    // o comportamento das comparações desordenadas.
    if (rng() % 16 == 0) {
      const double sp[] = {__builtin_nan(""), __builtin_inf(), -__builtin_inf(), -0.0, 0.0};
      fv = sp[rng() % 5];
    }
    if (a.kind == "f32") fv = (float)fv;
    return 0;
  }
  return (uint32_t)rng();
}

void fill_scratch(std::vector<uint8_t>& s, std::mt19937_64& rng) {
  // Mistura de bytes aleatórios, zeros, floats plausíveis e ponteiros válidos para a própria área.
  for (size_t i = 0; i < s.size(); i += 4) {
    uint32_t v; int k = rng() % 8;
    if (k < 2) v = 0;
    else if (k < 4) v = scratch_ptr(rng, 16);
    else if (k == 4) { float f = (float)((int)(rng() % 2000) - 1000) / 7.0f; std::memcpy(&v, &f, 4); }
    else if (k == 5) v = rng() % 64;
    else if (k == 6 && (rng() & 1)) v = kScratch + (uint32_t)(rng() % 64) * 64;   // objeto com vtable falsa
    else v = (uint32_t)rng();
    v = __builtin_bswap32(v); std::memcpy(&s[i], &v, 4);
  }
}

void fill_vtables(std::vector<uint8_t>& s) {
  // 64 objetos de 64 bytes no início da área: a palavra 0 de cada um aponta para uma
  // vtable em 0x40001000 + k*256, cujas entradas são endereços falsos registrados.
  for (int k = 0; k < 64; ++k) {
    uint32_t vt = __builtin_bswap32(kScratch + 0x1000 + k * 256);
    std::memcpy(&s[k * 64], &vt, 4);
    for (int e = 0; e < 64; ++e) {
      uint32_t fn = __builtin_bswap32(kFakeFn + 4 * ((k + e) % kFakeCount));
      std::memcpy(&s[0x1000 + k * 256 + e * 4], &fn, 4);
    }
  }
}

std::string diff(const State& a, const State& b, int callargs) {
  char buf[256];
  if (a.faulted != b.faulted) {
    snprintf(buf, sizeof buf, "falha de acesso só em %s (guest 0x%08" PRIxPTR ")", a.faulted ? "original" : "reconstruída",
             (uintptr_t)(a.faulted ? a.fault : b.fault)); return buf;
  }
  if (a.faulted) return "";   // ambas falharam: entrada inválida, não conta como prova nem como erro
  auto chk = [&](const char* n, uint64_t x, uint64_t y) -> std::string {
    if (x == y) return ""; snprintf(buf, sizeof buf, "%s: original 0x%" PRIx64 " reconstruída 0x%" PRIx64, n, x, y); return buf; };
  if (a.calls.size() != b.calls.size()) {
    snprintf(buf, sizeof buf, "chamadas: original %zu reconstruída %zu", a.calls.size(), b.calls.size()); return buf; }
  for (size_t i = 0; i < a.calls.size(); ++i) {
    const Call &x = a.calls[i], &y = b.calls[i];
    if (x.target != y.target) { snprintf(buf, sizeof buf, "chamada %zu: destino 0x%08x vs 0x%08x", i, x.target, y.target); return buf; }
    if (x.descriptor != y.descriptor) return "descritor de áudio recebido pela chamada";
    for (int k = 0; k < callargs; ++k) if (x.r[k] != y.r[k]) {
      snprintf(buf, sizeof buf, "chamada %zu (0x%08x): r%d original 0x%" PRIx64 " reconstruída 0x%" PRIx64, i, x.target, k + 3, x.r[k], y.r[k]); return buf; }
  }
  PPCContext ca = a.ctx, cb = b.ctx;
  std::string r;
  const int keep[] = {1, 2, 3, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};
  for (int n : keep) { std::string nm = "r" + std::to_string(n); if (!(r = chk(nm.c_str(), gpr(ca, n)->u64, gpr(cb, n)->u64)).empty()) return r; }
  const int fkeep[] = {1, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};
  for (int n : fkeep) {
    if (g_nan_payload_ok && fpr(ca, n)->f64 != fpr(ca, n)->f64 && fpr(cb, n)->f64 != fpr(cb, n)->f64) continue;
    std::string nm = "f" + std::to_string(n); if (!(r = chk(nm.c_str(), fpr(ca, n)->u64, fpr(cb, n)->u64)).empty()) return r; }
  auto cmpmem = [&](const char* n, const std::vector<uint8_t>& x, const std::vector<uint8_t>& y, uint32_t g, size_t from) -> std::string {
    for (size_t i = from; i < x.size(); ++i) if (x[i] != y[i]) {
      if (g_nan_payload_ok && i + 4 <= x.size()) {
        const size_t w = i & ~size_t(3); uint32_t a32, b32;
        std::memcpy(&a32, &x[w], 4); std::memcpy(&b32, &y[w], 4);
        if (is_nan32(a32) && is_nan32(b32)) { i = w + 3; continue; }
      }
      // Só para diagnóstico dos núcleos em float (NIER_AUDIO_FAST=1): NIER_VERIFY_TOL aceita diferença de arredondamento.
      static const float tol = std::getenv("NIER_VERIFY_TOL") ? float(std::atof(std::getenv("NIER_VERIFY_TOL"))) : 0.0f;
      if (tol > 0) {
        const size_t w = i & ~size_t(3); uint32_t ua, ub; float fa, fb;
        std::memcpy(&ua, &x[w], 4); std::memcpy(&ub, &y[w], 4); ua = __builtin_bswap32(ua); ub = __builtin_bswap32(ub);
        std::memcpy(&fa, &ua, 4); std::memcpy(&fb, &ub, 4);
        if (std::fabs(fa - fb) <= tol * std::max({std::fabs(fa), std::fabs(fb), 1.0f})) { i = w + 3; continue; }
      }
      snprintf(buf, sizeof buf, "%s: byte 0x%08zx original %02x reconstruída %02x", n, g + i, x[i], y[i]); return buf; }
    return ""; };
  if (!(r = cmpmem("dados", a.scratch, b.scratch, kScratch, 0)).empty()) return r;
  if (!(r = cmpmem("r13", a.tls, b.tls, kTls, 0)).empty()) return r;
  if (!(r = cmpmem("pilha", a.stack, b.stack, kStack, kSp - kStack)).empty()) return r;
  std::map<size_t, int> pages; for (auto& p : a.image_pages) pages[p.first] |= 1; for (auto& p : b.image_pages) pages[p.first] |= 2;
  for (auto& [pg, who] : pages) {
    const uint8_t* pa = who & 1 ? a.image_pages.at(pg).data() : g_pristine.data() + pg * kPage;
    const uint8_t* pb = who & 2 ? b.image_pages.at(pg).data() : g_pristine.data() + pg * kPage;
    for (size_t i = 0; i < kPage; ++i) if (pa[i] != pb[i]) {
      snprintf(buf, sizeof buf, "imagem: byte 0x%08llx original %02x reconstruída %02x",
               (unsigned long long)(kImageBase + pg * kPage + i), pa[i], pb[i]); return buf; }
  }
  return "";
}
}  // namespace

// Alvo indireto fora do código traduzido: tratar como falha de acesso controlada,
// no lugar do resolvedor do runtime (que aborta o processo).
static void bad_indirect(PPCContext& ctx, uint8_t*) {
  g_fault_addr = (uintptr_t)g_base + ctx.last_indirect_target;
  if (g_armed) siglongjmp(g_jmp, 1);
  _exit(98);
}
namespace rex::runtime {
PPCFunc* ResolveIndirectFunction(uint32_t) { return bad_indirect; }
}
// Erro fatal do guest (R6002/R6030 do CRT, trap de serviço): o runtime chamaria
// KeBugCheckEx e abortaria o processo; aqui vira falha controlada (guest 3).
namespace rex::kernel::xboxkrnl {
void KeBugCheckEx_entry(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
  g_fault_addr = (uintptr_t)g_base + 3;
  if (g_armed) siglongjmp(g_jmp, 1);
  _exit(97);
}
}
// `mftb` (relógio do console) determinístico: cada execução começa do mesmo valor e
// cada leitura avança um passo fixo, então original e reconstruída veem a mesma sequência.
namespace rex::chrono {
uint64_t Clock::QueryGuestTickCount() { g_tick += 0x3A7; return g_tick; }
}

// O runtime encerra o processo em erros fatais do guest. Dentro de uma execução,
// isso vira falha controlada; fora dela, encerra normalmente.
extern "C" void exit(int code) noexcept {
  if (g_armed) { g_fault_addr = (uintptr_t)g_base + 1; siglongjmp(g_jmp, 1); }   // guest 1 = exit() do runtime
  fflush(nullptr);
  _exit(code);
}
extern "C" void abort() noexcept {
  if (g_armed) { g_fault_addr = (uintptr_t)g_base + 2; siglongjmp(g_jmp, 1); }   // guest 2 = abort()/assert
  _exit(134);
}

// ---- medição de tempo: nativo (reconstruída) × tradução recompilada ----------
// Repete as mesmas entradas da verificação (mesma semente) e mede só a chamada da
// função, alternando original/reconstruída e ficando com o mínimo de `reps` repetições
// por entrada (tira o ruído de cache/escalonador). Soma os mínimos das entradas em que
// nenhuma das duas falhou. Gate da decomp (REGRAS-COMUNS): reconstruída <= original.
struct Timing { uint64_t orig_ns = 0, decomp_ns = 0; int inputs = 0; };
uint64_t g_overhead_ns = 0;   // custo de cronometrar uma chamada vazia (descontado dos dois lados)
void empty_fn(PPCContext&, uint8_t*) {}
void measure_overhead() {
  uint64_t best = UINT64_MAX;
  static PPCContext c{};
  PPCFunc* volatile fn = empty_fn;   // volatile: impede o compilador de sumir com a chamada
  for (int i = 0; i < 2000; ++i) { const uint64_t t0 = now_ns(); fn(c, g_base); best = std::min(best, now_ns() - t0); }
  g_overhead_ns = best;
}
Timing measure_time(PPCFunc* orig, PPCFunc* decomp, const PPCContext& in, const std::vector<uint8_t>& s,
                    const std::vector<uint8_t>& t, const std::vector<uint8_t>& st, int reps, Timing acc) {
  uint64_t mo = UINT64_MAX, md = UINT64_MAX; bool ok = true;
  g_keep_rw = true;
  for (int r = 0; r < reps && ok; ++r) {
    // ordem alternada: O D / D O, para nenhum lado ganhar sempre a cache quente
    for (int side = 0; side < 2; ++side) {
      const bool do_orig = ((r + side) & 1) == 0;
      State x = run(do_orig ? orig : decomp, in, s, t, st);
      if (x.faulted) { ok = false; break; }
      if (do_orig) mo = std::min(mo, g_last_ns); else md = std::min(md, g_last_ns);
    }
  }
  g_keep_rw = false;
  image_reset();   // volta a proteger a imagem para a verificação
  if (ok) {
    acc.orig_ns += mo > g_overhead_ns ? mo - g_overhead_ns : 0;
    acc.decomp_ns += md > g_overhead_ns ? md - g_overhead_ns : 0;
    ++acc.inputs;
  }
  return acc;
}

#include "fixtures_gravacao.h"

int main(int argc, char** argv) {
  const char* pe = getenv("NIER_PE");
  int trials = getenv("NIER_TRIALS") ? atoi(getenv("NIER_TRIALS")) : 2000;
  // Medição de tempo: NIER_TIME_INPUTS entradas válidas (padrão 64), NIER_TIME_REPS repetições (padrão 8).
  const int time_inputs = getenv("NIER_TIME_INPUTS") ? atoi(getenv("NIER_TIME_INPUTS")) : 64;
  const int time_reps = getenv("NIER_TIME_REPS") ? atoi(getenv("NIER_TIME_REPS")) : 12;
  // Gate de tempo: reconstruída <= original. A medição tem ruído de alguns ns mesmo com o mínimo
  // de várias repetições; o padrão aceita até 5 % acima como empate (NIER_TIME_SLACK=1.0 = estrito).
  const double time_slack = getenv("NIER_TIME_SLACK") ? atof(getenv("NIER_TIME_SLACK")) : 1.05;
  // Tolerância absoluta (ns por entrada) para funções menores que a resolução do relógio.
  const double time_abs = getenv("NIER_TIME_ABS") ? atof(getenv("NIER_TIME_ABS")) : 3.0;
  const char* only = argc > 1 ? argv[1] : nullptr;
  if (!pe) { fprintf(stderr, "defina NIER_PE=<default.pe privado>\n"); return 2; }
  FILE* f = fopen(pe, "rb"); if (!f) { perror(pe); return 2; }
  g_pristine.resize(kImageSize);
  size_t got = fread(g_pristine.data(), 1, kImageSize, f); fclose(f);
  if (got != kImageSize) { fprintf(stderr, "PE com tamanho %zu, esperado %llu\n", got, (unsigned long long)kImageSize); return 2; }

  // 4 GB de endereço do guest, alinhados a 64 KB, sem acesso por padrão.
  void* m = mmap(nullptr, (1ull << 32) + 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (m == MAP_FAILED) { perror("mmap"); return 2; }
  g_base = (uint8_t*)(((uintptr_t)m + 0xFFFF) & ~(uintptr_t)0xFFFF);
  map_rw(kImageBase, kImageSize);
  std::memcpy(g_base + kImageBase, g_pristine.data(), kImageSize);
  uint64_t ft = kImageBase + kImageSize, ftsz = (kCodeSize + kThunk) * 2;
  map_rw(ft, (ftsz + 0xFFFF) & ~0xFFFFull);
  size_t nfn = 0;
  for (PPCFuncMapping* p = PPCFuncMappings; p->host; ++p, ++nfn)
    *(PPCFunc**)(g_base + ft + (p->guest - kCodeBase) * 2) = p->host;
  install_fakes(g_base + ft, std::make_integer_sequence<int, kFakeCount>{});
  map_rw(kScratch, kScratchSize); map_rw(kTls, kTlsSize); map_rw(kStack, kStackSize);
  g_dirty.assign(kImageSize / kPage, 0);
  mprotect(g_base + kImageBase, kImageSize, PROT_READ);

  struct sigaction sa{}; sa.sa_sigaction = on_segv; sa.sa_flags = SA_SIGINFO | SA_NODEFER;
  sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
  sigaction(SIGFPE, &sa, nullptr); sigaction(SIGILL, &sa, nullptr);   // divisão por zero etc. contam como falha
  sigaction(SIGTRAP, &sa, nullptr); sigaction(SIGABRT, &sa, nullptr); // armadilhas e asserções do jogo também
  struct sigaction al{}; al.sa_handler = on_alarm; al.sa_flags = SA_NODEFER; sigaction(SIGALRM, &al, nullptr);

  measure_overhead();
  FILE* out = fopen(getenv("NIER_OUT") ? getenv("NIER_OUT") : "/dev/stdout", "w");
  if (!out) { perror("NIER_OUT"); return 2; }
  fprintf(out, "{\"tool\":\"nierverify\",\"functions_in_table\":%zu,\"trials\":%d,\"results\":[\n", nfn, trials);
  int bad = 0; bool first = true;
  int shard = 0, shards = 1;
  if (getenv("NIER_SHARD")) sscanf(getenv("NIER_SHARD"), "%d/%d", &shard, &shards);
  int idx = -1;
  for (auto& e : nierverify::registry()) {
    if (only && !strstr((std::string(",") + only + ",").c_str(), (std::string(",") + e.name + ",").c_str())) continue;
    if (++idx % shards != shard) continue;
    auto spec = parse_spec(e.spec);
    int callargs = spec.count("callargs") ? (int)spec["callargs"].lo : 6;
    g_callargs = callargs;
    g_callret_ptr = spec.count("callret") && spec["callret"].kind == "ptr";
    g_resample_source = spec.count("fixture") && spec["fixture"].kind == "resample_voice";
    g_factory_fixture = spec.count("fixture") && (spec["fixture"].kind == "priority_factory" || spec["fixture"].kind == "replacement_factory");
    g_bone_fixture=spec.count("fixture") && spec["fixture"].kind == "bone_hierarchy";
    g_voice_matrix = spec.count("fixture") && (spec["fixture"].kind == "voice_matrix" || spec["fixture"].kind == "voice_bus");
    g_stream_fixture = spec.count("fixture") && spec["fixture"].kind == "stream_pump";
    g_gain_packet = spec.count("fixture") && spec["fixture"].kind == "voice_gain";
    g_range_callback = spec.count("fixture") && spec["fixture"].kind == "range_callback";
    g_nan_payload_ok = spec.count("nan") && spec["nan"].kind == "payload";
    std::mt19937_64 rng(0x4E4945520000ull ^ e.addr);
    int ok = 0, both_fault = 0; std::string err; Timing tm;
    std::vector<uint8_t> s(kScratchSize), t(kTlsSize), st(kStackSize);
    for (int i = 0; i < trials && err.empty(); ++i) {
      fill_scratch(s, rng); fill_vtables(s); fill_scratch(t, rng); fill_scratch(st, rng);
      PPCContext in{};
      in.fpscr.InitHost();  // Mesma política de exceções FP do runtime; csr=0 cria SIGFPE espúrio.
      for (int n = 0; n < 32; ++n) gpr(in, n)->u64 = rng();
      for (int n = 0; n < 32; ++n) fpr(in, n)->f64 = (double)((int64_t)(rng() % 20000) - 10000) / 16.0;
      in.r1.u64 = kSp; in.r13.u64 = kTls + 0x100; in.lr = 0x82000000;
      // Registradores sem especificação recebem ponteiro válido ou inteiro pequeno.
      for (int n = 3; n <= 10; ++n) {
        std::string k = "r" + std::to_string(n);
        if (spec.count(k)) { bool fl; double fv; gpr(in, n)->u64 = gen_value(spec[k], rng, fl, fv); }
        else gpr(in, n)->u64 = (rng() & 1) ? scratch_ptr(rng, 16) : rng() % 256;
      }
      for (int n = 1; n <= 8; ++n) {
        std::string k = "f" + std::to_string(n);
        if (spec.count(k)) { bool fl; double fv = 0; gen_value(spec[k], rng, fl, fv); fpr(in, n)->f64 = fv; }
      }
      // Caminhos de ponteiros: "@r3.0.10896=ptr" grava, em (ld32(r3+0))+10896, um valor gerado.
      if (spec.count("fixture") && spec["fixture"].kind == "material_keys") {
        const uint32_t pos = 0x8000 + rng() % 16;
        const int32_t count = i % 13 == 0 ? -1 : int32_t(rng() % 64);
        auto put = [&](uint32_t off, uint32_t value) {
          value = __builtin_bswap32(value);
          std::memcpy(s.data()+off, &value, 4);
        };
        put(pos,uint32_t(count));
        in.r3.u64 = kScratch + pos;
        in.r4.u64 = uint32_t(rng());
        const int hit = count > 0 && i % 3 ? int(rng() % count) : -1;
        for (int j = 0; j < count; ++j) put(pos+4+108*j,j == hit || (j == hit+1 && hit>=0 && i%2) ? in.r4.u32 : uint32_t(rng()));
      }
      if (auto it = spec.find("fixture"); it != spec.end()) {
        const auto& fixture = it->second.kind;
        auto put = [&](uint32_t address, uint32_t value) {
          value = __builtin_bswap32(value);
          std::memcpy(s.data() + (address - kScratch), &value, 4);
        };
        const uint32_t object = kScratch + 0x10000, data = object + 0x1000;
        if (fixture == "frustum") {
          in.r3.u64=object; in.r4.u64=data;
          auto real=[&](uint32_t addr,float value) {
            uint32_t word; std::memcpy(&word,&value,4); put(addr,word);
          };
          for (unsigned plane=0;plane<6;++plane)
            for (unsigned k=0;k<4;++k)
              real(object+plane*16+k*4,k==3 ? 2.f : k==plane/2 ? (plane%2 ? 1.f : -1.f) : 0.f);
          for (unsigned k=0;k<3;++k) {
            const float center=(int(rng()%65)-32)/8.f;
            const float width=float(rng()%17)/8.f;
            real(data+k*4,e.addr==0x82605800 ? center-width : center);
            real(data+16+k*4,center+width);
          }
          real(data+12,i%11 ? float(i%17)/8.f : 0.f);
        } else if (fixture == "bone_hierarchy") {
          const uint32_t flags=data,parents=data+64,matrices=kScratch+0x20000;
          const unsigned count=2+rng()%15;
          for (unsigned b=0;b<count;++b) {
            uint16_t parent=__builtin_bswap16(b ? uint16_t((b-1)/2) : uint16_t(65535));
            std::memcpy(s.data()+parents-kScratch+2*b,&parent,2);
            s[flags-kScratch+b]=uint8_t((i+b)%3!=0);
            for (unsigned k=0;k<16;++k) {
              const float v=(k%5==0?1.f:0.f)+(int(rng()%17)-8)/32.f;
              uint32_t w; std::memcpy(&w,&v,4); put(matrices+64*b+4*k,w);
            }
          }
          if (e.addr==0x821898f0) {
            in.r3.u64=i%7?count:0; in.r4.u64=matrices; in.r5.u64=parents; in.r6.u64=flags;
          } else {
            in.r3.u64=count-1; in.r4.u64=flags; in.r5.u64=(count-2)/2; in.r6.u64=parents;
          }
        } else if (fixture == "pose_tracks") {
          const uint32_t player=object, skeleton=data, clip=data+2048, keyHints=data+1024;
          const unsigned bones=1+rng()%8, animated=rng()%10;
          in.r3.u64=player; in.r4.u64=i%23 ? kScratch+0x34000 : 0;
          put(player+24,i%17?skeleton:0); put(player+28,i%19?clip:0);
          put(player+36,i%2?keyHints:0); put(player+4,0x3fc00000);
          s[player+52-kScratch]=i%3!=0; s[player+53-kScratch]=i%4!=0;
          put(skeleton+36,bones); put(skeleton+64,128); put(clip+4,(8u<<16)|animated);
          for (unsigned part=0;part<3;++part) {
            const uint32_t table=clip+512+1024*part;
            put(clip+148+4*part,table-clip);
            for (unsigned b=0;b<bones;++b) {
              const uint32_t track=table+64+96*b;
              put(table+4*b,(b+i+part)%4 ? track-table : 0);
              put(track,2u<<16); put(track+4,3u<<16);
              for (unsigned j=0;j<8;++j) put(track+8+4*j,0x3f000000+(rng()%0x400000));
              uint16_t hint=__builtin_bswap16(i%3?0:65535);
              std::memcpy(s.data()+keyHints-kScratch+6*b+2*part,&hint,2);
            }
          }
        } else if (fixture == "adx_fields") {
          in.r3.u64=object; in.r4.u64=i%9 ? 64 : rng()%20;
          for (unsigned n=5;n<=10;++n) gpr(in,n)->u64=data+32*(n-5);
          uint32_t out=__builtin_bswap32(data+256);
          std::memcpy(st.data()+kSp-kStack+84,&out,4);
          out=__builtin_bswap32(data+260); std::memcpy(st.data()+kSp-kStack+92,&out,4);
          put(object,(i%5?0x80000000u:0u) | (i%6 ? 60 : 16));
          put(object+4,0x03120400 | (rng()%8));
          s[object+18-kScratch]=i%6;
          if (i%7==0) s[object+6-kScratch]=0;
        } else if (fixture == "stream_pump") {
          const unsigned channels=1+i%3, samples=32*(1+i%3);
          const uint32_t decoder=data+512, input=kScratch+0x20000;
          const bool header=(i%4==0), marker=(i%8==1);
          in.r3.u64=object;
          put(object+4,kScratch); put(object+188,decoder);
          put(object+56,i%11==0?2:1); put(object+60,i%13!=0);
          put(object+44,channels); put(object+48,samples); put(object+68,0);
          put(object+72,i%7 ? 0 : kFakeFn+4*57); put(object+76,object);
          put(object+308,header ? 0 : 1); s[object+65-kScratch]=i%3==0;
          std::memset(s.data()+decoder-kScratch,0,108);
          s[decoder-kScratch]=channels;
          for (unsigned ch=1; ch<=channels;++ch) {
            put(object+4+4*ch,kScratch+64*ch);
            put(kScratch+0x5600+16*ch,kScratch+0x28000+ch*1024);
            put(kScratch+0x5604+16*ch,i%9==0 ? 0 : samples*4);
          }
          if (header) {
            std::memset(s.data()+input-kScratch,0,72);
            put(input,0x80000044); put(input+4,0x03120400|channels);
            put(input+8,48000); put(input+12,samples); put(input+16,0x01f40300);
          }
          const unsigned prefix=header?72:0;
          const unsigned dataBytes=samples/32*18*channels;
          for (unsigned n=0;n<dataBytes;n+=18) {
            s[input-kScratch+prefix+n]=0; s[input-kScratch+prefix+n+1]=15;
          }
          if (marker) put(input,0x8001000c);
          put(kScratch+0x5600,input); put(kScratch+0x5604,i%10 ? prefix+dataBytes : 0);
        } else if (fixture == "occupancy_level") {
          in.r3.u64=object;
          const unsigned terminal=spec.at("terminal").lo;
          in.r4.u64=i%9 ? rng()%terminal : terminal;
          in.r5.u64=rng()%256;
          in.r6.u64=in.r5.u32+1+rng()%256;
          if (i%4<2) std::memset(s.data()+object-kScratch,i%4 ? 0xff : 0,32768);
        } else if (fixture == "word_search") {
          in.r3.u64=data; in.r4.u64=rng()%3; in.r5.u64=rng()%65;
          in.r6.u64=in.r5.u32+rng()%(65-in.r5.u32);
          put(data,uint32_t(rng())); put(data+4,uint32_t(rng()));
        } else if (fixture == "collision_xyz") {
          in.r3.u64=object; in.r4.u64=data; in.r5.u64=data+512;
          const uint32_t mesh=object+64, src=data+2048+(i%4), dst=i%4 ? data+4096+i%4 : src+4;
          put(object+16,mesh); put(data+4,i%65);
          put(mesh+156,(i%4)<<16); put(mesh+140,src); put(mesh+24,dst);
        } else if (fixture == "priority_factory" || fixture == "replacement_factory") {
          in.r3.u64 = object;
          const uint32_t child = kScratch + 64, queued = kScratch + 128;
          put(object + 20, i % 3 ? child : 0);
          put(object + 36, i % 3 ? child : 0);
          put(object + 24, i % 5 ? queued : 0);
          put(child + 8, i % 3 == 1 ? INT32_MAX : 0x80000000u);
          put(kScratch + 0x5504, 0x82000000 + uint32_t(rng()%4096));
          s[0x5400] = i % 7 != 0;
        } else if (fixture == "voice_gain") {
          in.r3.u64=object; in.r4.u64=data;
          put(object+8,object+512); put(object+512,i%9?kScratch:0);
          const unsigned gains[] = {0x3f800000,0,0x3f000000,0x3e800000,0xbf000000};
          put(object+260,gains[i%5]); put(object+264,i%3 ? gains[i%5] : 0x3f400000);
          in.f1.f64=i%3 ? 1.0 : 0.75;
          const uint32_t env=data+2048;
          put(object+28,0x3f800000); put(object+32,i%31); put(object+36,i%4);
          put(object+232,i%4 ? env : 0);
          for (unsigned j=0;j<4;++j) {
            put(env+20*j,0x3B800000); put(env+20*j+4,0x3f000000);
            put(env+20*j+8,1); put(env+20*j+12,(j+1)*32); put(env+20*j+16,0);
          }
          put(env+80,4); put(env+88,0x3f400000); put(env+92,0);
          s[0x5400]=rng()%9; s[0x5403]=uint8_t(rng());
          put(data+64,8); put(data+68,0); put(data+72,i%129); put(data+76,0x473b8000);
          for (unsigned ch=0; ch<8; ++ch) put(data+4*ch,(i+ch)%11 ? kScratch+0x28000+ch*516 : 0);
        } else if (fixture == "voice_matrix" || fixture == "voice_bus") {
          const uint32_t output = object, voice = data;
          in.r4.u64 = output; in.r5.u64 = voice;
          put(voice, kScratch);
          if (fixture == "voice_bus") {
            const uint32_t bus=data+1024, slots=data+1152;
            in.r3.u64=bus;
            put(bus+32,i%4); put(bus+40,slots);
            put(slots,voice); put(slots+4,0); put(slots+8,voice);
          }
          const unsigned samples = (1 + i%8)*8, channels = 1+i%8;
          s[0x5400] = channels; s[0x5401] = samples; s[0x5402] = i%7 != 0; s[0x5403] = uint8_t(rng());
          put(output+64, 1 + rng()%16); put(output+72,samples);
          for (unsigned ch=0; ch<16; ++ch)
            put(output+ch*4, fixture == "voice_bus" || (i+ch)%11 ? kScratch+0x28000+ch*516 : 0);
          for (unsigned n=0; n<72; ++n) {
            const uint32_t gains[] = {0,0x3f800000,0x3f000000,0xbf000000};
            const uint32_t gain = gains[rng()%4];
            put(voice+4+n*4,gain); put(voice+292+n*4,i%3 ? gain : gains[rng()%4]);
          }
        } else if (fixture == "constant_copy") {
          in.r3.u64 = object + i%16;
          in.r4.u64 = rng()%32;
          in.r6.u64 = i%19;
          const uint32_t dst = (in.r3.u32 + (uint32_t(spec.at("first").lo) + in.r4.u32)*16) & ~15u;
          in.r5.u64 = i%3 ? dst + int(rng()%127)-63 : data + i%16;
        } else if (fixture == "sampled_curve") {
          in.r3.u64 = object;
          in.r4.u64 = rng()%35;
          in.f1.f64 = double(rng()%257)/256;
          const unsigned count = i%3 ? 1+rng()%24 : 0;
          put(object, count);
          for (unsigned n=0; n<64; ++n) {
            const float v = n%2 ? (int(rng()%1025)-512)/16.f : float(n)/32.f;
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            put(object+4+n*4, bits);
          }
        } else if (fixture == "bucket_links") {
          in.r3.u64 = object;
          for (unsigned n = 0; n <= 1024; ++n) {
            const uint32_t entry = object + n * 32, neighbor = entry + 8;
            const uint32_t other = (n+i) % 3 ? neighbor : entry;
            put(entry, other); put(entry+4, other);
            put(neighbor, entry); put(neighbor+4, entry);
          }
          // An aliased link makes an extra unlink of an interior entry observable.
          const uint32_t aliased = object + 512*32;
          if (i % 4 == 0) {
            put(aliased, aliased + 8);
            put(aliased+4, aliased + 4);
          }
        } else if (fixture == "angle_lanes") {
          in.r3.u64 = data;
          for (unsigned lane = 0; lane < 4; ++lane) {
            float f = float(int(rng()%20001)-10000) / 256.f;
            if (i % 7 == 0) f = (int(rng()%25)-12) * 1.57079632679f;
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            put(data+4*lane, i % 11 ? bits : uint32_t(rng()));
          }
          if (i % 4 == 1) in.r4 = in.r3;
          if (i % 4 == 2) in.r5 = in.r4;
        } else if (fixture == "particle_basis") {
          const unsigned count = i % 6, head = spec.at("head").lo;
          const unsigned link = spec.at("link").lo, matrix = spec.at("matrix").lo;
          in.r3.u64 = object;
          const uint32_t first = kScratch + 0x22000;
          put(object + head, count ? first : 0);
          for (unsigned n = 0; n < count; ++n) {
            const uint32_t node = first + n * 8192;
            put(node + link, n+1 < count ? node + 8192 : 0);
            for (unsigned k = 0; k < 16; ++k) {
              float f = i % 13 ? (int(rng()%801)-400) / 16.f : 0.f;
              uint32_t bits;
              std::memcpy(&bits, &f, 4);
              put(node + matrix + k * 4, bits);
            }
          }
        } else if (fixture == "particle_release") {
          const uint32_t pool = kScratch + 256, node = data + 8192;
          const uint32_t prev = i % 3 ? data + 16384 : 0;
          const uint32_t next = i % 5 ? data + 24576 : 0;
          const unsigned link = spec.at("link").lo, tail = spec.at("tail").lo, free = spec.at("free").lo;
          in.r3.u64 = pool;
          in.r4.u64 = data;
          put(data, i % 13 ? node : 0);
          put(pool + tail, next ? next : node);
          put(pool + tail + 4, prev ? prev : node);
          put(pool + free, i % 2 ? data + 32768 : 0);
          put(pool + free + 4, 1 + bool(prev) + bool(next));
          put(node + link, prev);
          put(node + link + 4, next);
          s[node + link + 8 - kScratch] = i % 7 != 0;
        } else if (fixture == "optional_child") {
          put(in.r3.u32 + spec.at("head").lo, i % 3 ? data : 0);
        } else if (fixture == "count_chain") {
          in.r3.u64 = object;
          const unsigned count = i % 21;
          put(object + spec.at("head").lo, count ? data : 0);
          for (unsigned n = 0; n < count; ++n) {
            put(data + n*32, n+1 < count ? data + (n+1)*32 : 0);
            put(data + n*32 + 20, uint32_t(rng()));
          }
        } else if (fixture == "recycle_chain") {
          in.r3.u64 = object;
          const unsigned link = spec.at("next").lo, count = i % 7;
          const unsigned stride = (link + 32 + 15) & ~15u;
          const uint32_t fields = object + spec.at("first").lo;
          put(object, count);
          put(object + 4, data);
          put(fields, count ? data : 0);
          put(fields + 4, count ? data + (count-1)*stride : 0);
          put(fields + 12, i % 5 ? data + 7*stride : 0);
          put(fields + 16, count);
          for (unsigned n = 0; n < count; ++n) {
            put(data + n*stride + link, n+1 < count ? data + (n+1)*stride : 0);
            put(data + n*stride + link+4, n ? data + (n-1)*stride : 0);
          }
        } else if (fixture == "vector_lengths" && i % 4) {
          const bool segment = e.addr == 0x8219c748;
          in.r3.u64 = object;
          in.r4.u64 = data;
          in.r5.u64 = data + 32;
          for (unsigned lane = 0; lane < 4; ++lane) {
            const float a = i % 4 == 1 ? 0.f : float(int(rng()%2048) - 1024)/16.f;
            const float b = i % 4 == 2 ? a : a + float(lane + 1);
            uint32_t bits;
            std::memcpy(&bits, &a, 4);
            put((segment ? data : object) + lane * 4, bits);
            std::memcpy(&bits, &b, 4);
            put(data + 32 + lane * 4, bits);
          }
        } else if (fixture == "optional_source") {
          if (i % 3 == 0) in.r4.u64 = 0;
        } else if (fixture == "key_chain") {
          in.r3.u64 = object;
          const unsigned head = spec.at("head").lo, next = spec.at("next").lo;
          const unsigned count = unsigned(i % 10);
          const unsigned match = count && i % 3 ? rng() % count : count;
          put(object + head, count ? data : 0);
          for (unsigned n = 0; n < count; ++n) {
            put(data + n * 80, n == match ? in.r4.u32 : ~in.r4.u32);
            put(data + n * 80 + next, n + 1 == count ? 0 : data + (n + 1) * 80);
          }
        } else if (fixture == "span_queue") {
          const unsigned side = rng() % 2, count = i % 6;
          const uint32_t packet = data + 512, output = data + 544;
          in.r3.u64 = object;
          in.r4.u64 = side;
          in.r5.u64 = e.addr == 0x8250ac10 ? uint32_t(i % 49) : packet;
          in.r6.u64 = output;
          put(object + 8, 0);
          put(object + 12, (i / 3) % 2);
          put(object + 16 + side * 4, count ? data : 0);
          put(object + 36, i % 7 ? data + 256 : 0);
          put(data + 256, data + 272);
          for (unsigned n = 0; n < count; ++n) {
            put(data + n * 16, n + 1 < count ? data + (n + 1)*16 : 0);
            put(data + n * 16 + 8, 1024 + n * 32);
            put(data + n * 16 + 12, 32);
          }
          const uint32_t size = i % 8 ? 16 : 0;
          const uint32_t adjacent = e.addr == 0x8250ade8 ? 1024 - size : 1024 + count * 32;
          put(packet, i % 11 == 0 ? 0 : i % 2 ? adjacent : 4096);
          put(packet + 4, size);
        } else if (fixture == "matrix_rows") {
          // Align the two matrix fields to the same row or to adjacent rows.
          const int32_t offset = int32_t(spec.at("offset").lo);
          if (i % 4) in.r4.u64 = in.r3.u32 + offset + ((i % 4) - 2) * 16;
        } else if (fixture == "packet_callback") {
          put(in.r3.u32 + 60, i % 2 ? kFakeFn + 4*(rng() % kFakeCount) : 0);
        } else if (fixture == "audio_free_blocks") {
          in.r3.u64 = object;
          constexpr uint32_t alignments[] = {0, 8, 16, 32, 24, 257, 65535};
          in.r5.u64 = alignments[i % 7];
          in.r4.u64 = i % 8 == 0 ? uint32_t(rng()) : rng() % 192;
          put(object + 20, data);
          for (unsigned n = 0; n < 12; ++n) {
            const uint32_t entry = data + 64*n;
            put(entry, n < 11 ? entry + 64 : 0);
            put(entry + 8, i % 6 == 0 ? in.r4.u32 : rng() % 128);
            put(entry + 12, uint32_t(rng() % 2) << 24 | uint32_t(rng() % 3) << 16 | uint32_t(rng() % 32));
            put(entry + 16, uint32_t(rng() % 96) << 16);
          }
        } else if (fixture == "audio_packet_header") {
          put(in.r3.u32, (i % 2 ? 0x80010000u : 0u) | (rng() & 0xffff));
        } else if (fixture == "audio_slots") {
          in.r3.u64 = object;
          const unsigned count = rng() % 65;
          put(object + 32, count);
          put(object + 40, data);
          put(object + 44, data + 512);
          const unsigned freeSlot = count && i % 3 ? rng() % count : count;
          for (unsigned n = 0; n < count; ++n) put(data + n*4, n == freeSlot ? 0 : 1 + n);
        } else if (fixture == "loop_cursor") {
          in.r3.u64 = object;
          put(object + 108, data);
          put(data + 84, i % 7 == 0 ? 0 : i % 2 ? rng() % 128 : uint32_t(rng()));
          s[object - kScratch + 1824] = i % 4;
          put(object + 1828, i % 5 ? rng() % 48 : uint32_t(rng()));
          put(object + 1832, i % 6 == 0 ? 0 : i % 5 ? rng() % 48 : uint32_t(rng()));
        } else if (fixture == "optional_callback") {
          in.r3.u64 = object;
          put(object + 16, i % 4 ? kFakeFn + 4*(rng() % kFakeCount) : 0);
        } else if (fixture == "scene_ids") {
          in.r3.u64 = object;
          const int count = i % 8 ? int(rng() % 97) : -1;
          put(object + 4, uint32_t(count));
          const int match = count > 0 && i % 3 ? int(rng() % count) : -1;
          for (int n = 0; n < count; ++n) put(object + 12 + 4*n,
              uint32_t(n == match ? in.r4.u16 : rng() & 0xffff) << 16);
        } else if (fixture == "record_list") {
          for (unsigned n = 0; n < 4; ++n) {
            put(data + n*8, data + ((n + 1) % 4)*8);
            put(data + n*8 + 4, data + ((n + 3) % 4)*8);
          }
          in.r4.u64 = data + (rng() % 4)*8;
          in.r5.u64 = data + (rng() % 4)*8;
        } else if (fixture == "vector_copy_overlap") {
          if (i % 3) in.r3.u64 = in.r4.u32 + (i % 3 == 1 ? 16 : -16);
        } else if (fixture == "record_queue") {
          in.r3.u64 = object;
          const uint32_t dest = data + i % 16;
          put(object + 4, i % 4 == 0 ? 47 : 128);
          put(object + 12, dest);
          put(object + 16, i % 7 ? dest : 0);
          put(object + 20, i % 11 == 0);
          if (i % 3 == 0) {
            if (e.addr == 0x825b6440) in.r5.u64 = data + 16;
            else in.r4.u64 = data + 16;
          }
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "range_alias") {
        switch (i % 6) {
          case 1: in.r5 = in.r3; break;
          case 2: in.r6 = in.r3; break;
          case 3: in.r6 = in.r5; break;
          case 4: in.r5.u64 = in.r3.u32 + 4; break;
          case 5: in.r6.u64 = in.r5.u32 + 4; break;
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "distance_limit" && i % 4 != 0) {
        // Identity basis, translated origin and query exactly on or beside the sphere.
        const uint32_t object = kScratch + 0x8000, query = object + 2048;
        auto put = [&](uint32_t address, float value) {
          uint32_t bits;
          std::memcpy(&bits, &value, 4);
          bits = __builtin_bswap32(bits);
          std::memcpy(s.data() + address - kScratch, &bits, 4);
        };
        in.r3.u64 = object;
        in.r4.u64 = query;
        in.f1.f64 = 1.0;
        put(object + 2016, 2.0f);
        const unsigned axis = (i / 4) % 3;
        for (unsigned lane = 0; lane < 4; ++lane) {
          for (unsigned row = 0; row < 3; ++row)
            put(object + 96 + row * 16 + lane * 4, float(row == lane));
          put(object + 384 + lane * 4, 1.0f);
          put(object + 144 + lane * 4, 2.0f);
          float point = lane == axis ? 6.0f : 3.0f;
          if (lane == axis && i % 4 != 1)
            point = std::nextafter(point, i % 4 == 2 ? 7.0f : 5.0f);
          put(query + lane * 4, point);
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "matrix_alias") {
        if (i % 4 == 1) in.r3.u64 = in.r4.u32;
        if (i % 4 == 2) in.r3.u64 = in.r5.u32 + 16;
        if (i % 4 == 3) in.r4.u64 = in.r5.u32;
      }
      if (spec.count("fixture") && (spec["fixture"].kind == "rotation_keys" || spec["fixture"].kind == "translation_keys")) {
        const uint32_t clip=0x5000, table=0x5400, track=0x6000;
        auto put32=[&](uint32_t off,uint32_t v){v=__builtin_bswap32(v);std::memcpy(s.data()+off,&v,4);};
        auto put16=[&](uint32_t off,uint16_t v){v=__builtin_bswap16(v);std::memcpy(s.data()+off,&v,2);};
        const unsigned chan=rng()%8, n=2+rng()%32;
        in.r3.u64=kScratch+clip; in.r4.u64=kScratch+0x8000+rng()%16;
        in.r5.u64=chan; in.r7.u64=i%2?rng()%n:0xffff;
        put32(clip+(e.addr == 0x8218d670 ? 156 : e.addr == 0x8218d508 ? 152 : 148),table-clip); put32(table+4*chan,i%17 ? track-table : 0);
        put16(track,n);
        unsigned time=0;
        for(unsigned j=0;j<n;++j) {
          put16(track+2+2*j,time);
          if(j+1<n) time+=i%9 ? 1+rng()%15 : rng()%2;
        }
        put16(clip+4,time+1);
        if (e.addr == 0x8218d508 || e.addr == 0x8218d670) {
          const unsigned values = track + ((n + 2) / 2) * 4;
          for (unsigned j = 0; j < (n + 1) * 3; ++j) {
            float v = float(int(rng() % 4001) - 2000) / 16;
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            put32(values + 4*j, bits);
          }
        }
        in.f1.f64=i%7 ? double(rng()%(64*(time+1)))/64. : time;
        if (e.addr==0x8218d120) {
          in.r5.u64=kScratch+track; in.r6.u64=in.r7.u64;
          if (i%11==0) { in.r6.u64=0; in.f1.f64=-1.25; }
          if (i%17==0) { in.r6.u64=0; in.f1.f64=std::numeric_limits<double>::quiet_NaN(); }
          if (i%23==0) in.f1.f64=time+12.5;
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "biquad_channels") {
        const uint32_t effect=0x5000, channels=0x7000;
        auto put = [&](uint32_t off,uint32_t word) {
          word=__builtin_bswap32(word); std::memcpy(s.data()+off,&word,4);
        };
        const unsigned count=rng()%9;
        in.r3.u64=kScratch+effect; in.r4.u64=kScratch+channels;
        put(effect+8,kScratch+0x9000); put(0x9000,i%3?kScratch:0);
        put(effect+1216,i%17 ? 0x3f800000 : 0); put(effect+1220,i%19 ? 0x3f800000 : 0);
        put(channels+68,count); put(channels+64,i%7 ? count : rng()%(count+1));
        put(channels+72,i%9 ? rng()%260 : 0);
        for(unsigned ch=0;ch<count;++ch) {
          const uint32_t buffer=0x10000+2048*ch+(i%31==0 ? 1 : 0);
          put(channels+4*ch,kScratch+buffer);
          s[channels+80+ch]=rng()%3;
          // Exercise stable filters and real signed samples, including unaligned
          // data. The remaining aligned blocks keep the exceptional bit patterns.
          if (i%8 || i%31==0) {
            auto real = [&](uint32_t addr,float value) {
              uint32_t word; std::memcpy(&word,&value,4); put(addr,word);
            };
            const uint32_t section=effect+112+148*ch;
            for (int off : {-76,-64,-60,-32,-28,0,4,8,36,40})
              real(section+off,float(int(rng()%201)-100)/256.f);
            for (unsigned j=0;j<260;++j)
              real(buffer+4*j,float(int(rng()%32769)-16384)/16384.f);
          }
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "audio_ring") {
        const uint32_t ring = 0x5000, data = 0x8000, span = 0xa000;
        auto put = [&](uint32_t off, uint32_t word) {
          word = __builtin_bswap32(word);
          std::memcpy(s.data() + off, &word, 4);
        };
        const uint32_t cap = i % 31 == 0 ? 0 : 1 + rng()%2048;
        const uint32_t pos = rng()%(cap+1), count = i%7 ? rng()%129 : 0;
        const uint32_t mode = i%19 ? rng()%2 : uint32_t(rng());
        put(ring+8,0);
        put(ring+16,rng()%(cap+1)); put(ring+20,rng()%(cap+1));
        put(ring+24,pos); put(ring+28,pos);
        put(ring+32,kScratch+data); put(ring+36,cap); put(ring+40,rng()%129);
        put(span,i%13==0 ? 0 : kScratch+data+((i%3 && cap) ? (pos+cap-(count%cap))%cap : pos));
        put(span+4,count);
        in.r3.u64=kScratch+ring; in.r4.u64=mode;
        in.r5.u64=e.addr==0x8250c918 ? (i%3 ? UINT32_MAX : rng()%512) : kScratch+span;
        in.r6.u64=kScratch+span;
      }
      if (spec.count("fixture") && spec["fixture"].kind == "ray_meshes") {
        auto put = [&](uint32_t off,uint32_t word) { word=__builtin_bswap32(word); std::memcpy(s.data()+off,&word,4); };
        auto real = [&](uint32_t off,float v) { uint32_t w; std::memcpy(&w,&v,4); put(off,w); };
        const uint32_t ray=0x5000+i%4, groups=0x7000, hit=0x8000, bounds=0x8800;
        const unsigned count=i%7;
        in.r3.u64=kScratch+ray; in.r4.u64=count; in.r5.u64=kScratch+groups;
        in.r6.u64=i%5 ? 0 : kScratch+bounds; in.r7.u64=kScratch+hit;
        real(ray,.125f); real(ray+4,.25f); real(ray+8,9.f);
        real(ray+12,0.f); real(ray+16,0.f); real(ray+20,i%9 ? -1.f : 0.f); real(ray+24,128.f);
        real(hit+4,i%23 ? 128.f : 0.f);
        for (uint32_t j=0;j<count;++j) {
          uint32_t g=groups+j*32, idx=0xa000+j*256, vtx=0xb000+j*1024, mat=0xd000+j*128;
          const unsigned tris=rng()%12;
          real(bounds+4*j,float(j));
          put(g+8,tris); put(g+16,i%3 ? kScratch+mat : 0);
          put(g+20,kScratch+idx); put(g+24,kScratch+vtx);
          for(unsigned m=0;m<32;++m) real(mat+4*m,m%16%5==0 ? 1.f : 0.f);
          if (i%2) { real(mat+64+48,.125f); real(mat+64+20,1.5f); real(mat+4,.125f); }
          for(unsigned k=0;k<tris;++k) {
            unsigned id=3*k;
            put(idx+8*k,(id<<16)|(id+1)); put(idx+8*k+4,((id+2)<<16)|(rng()%32768));
            float h=float(int(rng()%60)-30)/4, skew=float(int(rng()%30)-15)/40;
            for(unsigned v=0;v<3;++v) {
              real(vtx+12*(id+v),v==1 ? 2.f+skew : -.25f);
              real(vtx+12*(id+v)+4,v==2 ? 1.5f : -.25f);
              real(vtx+12*(id+v)+8,h+v*skew);
            }
          }
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "ray_triangle") {
        auto put = [&](uint32_t addr, float value) {
          uint32_t w;
          std::memcpy(&w, &value, 4);
          w = __builtin_bswap32(w);
          std::memcpy(s.data() + addr, &w, 4);
        };
        const uint32_t third = __builtin_bswap32(kScratch + 0x7800);
        std::memcpy(st.data() + (kSp - kStack) + 84, &third, 4);
        for (unsigned reg = 3; reg <= 10; ++reg) {
          const uint32_t addr = 0x6000 + 48 * reg;
          gpr(in, reg)->u64 = kScratch + addr + rng()%16;
          for (unsigned axis = 0; axis < 4; ++axis) {
            float x = float(int(rng()%201)-100) / 29;
            if (i%4) {
              if (reg == 3) x = axis == 2 ? 1.f : float(int(rng()%121)-10) / 100;
              if (reg == 4) x = axis == 2 ? (i%11 == 0 ? .5f : -1.f) : 0.f;
              if (reg == 5) x = i%17 ? 8.f : .5f;
              if (reg == 6) x = 0;
              if (reg == 7) x = axis == 0 ? 1.f : 0.f;
              if (reg == 8) x = axis == 1 ? 1.f : 0.f;
              if (i%13 == 0 && (reg == 3 || reg == 4) && axis == 2) x = 0;
            }
            put(addr + axis*4,x);
          }
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "spatial_hash") {
        const uint32_t grid = 0x6000, ray = 0x6400;
        auto put = [&](uint32_t off, uint32_t word) {
          word = __builtin_bswap32(word);
          std::memcpy(s.data() + off, &word, 4);
        };
        auto real = [&](uint32_t off, float value) {
          uint32_t w;
          std::memcpy(&w, &value, 4);
          put(off, w);
        };
        auto coord = [&]() { return float(int(rng() % 2001) - 1000) / 127.f; };
        const unsigned bins = 1 + rng() % 43, levels = rng() % 5, slot = rng() % 4;
        in.r3.u64 = kScratch + grid;
        in.r4.u64 = kScratch + ray + (i % 21 ? 0 : i % 16);
        in.r5.u64 = slot;
        put(grid + 52, i % 23 != 0);
        put(grid + 56, 0);
        put(grid + 60, i % 13 ? rng() % 16 : 0);
        put(grid + 68, levels);
        put(grid + 72, bins);
        put(grid + 88, kScratch + 0x6800);
        put(grid + 100, kScratch + 0x7000);
        put(grid + 112, kScratch + 0x7500);
        put(grid + 120, kScratch + 0x7800);
        put(0x7800 + 4 * slot, kScratch + 0x20000);
        const float length = i % 19 == 0 ? 0 : coord();
        real(ray + 12, length);
        for (unsigned axis = 0; axis < 3; ++axis) {
          real(grid + 16 + 4*axis, 1.f + float(rng() % 16) / 8.f);
          real(ray + 4*axis, i % 7 ? coord() : float(int(rng()%5)-2));
          real(ray + 16 + 4*axis, i % (axis+3) ? coord() / 4.f : 0);
        }
        uint32_t at = 0x9000;
        for (unsigned j = 0; j < bins; ++j) {
          const unsigned n = rng() % 8;
          put(0x6800 + 4*j, n ? kScratch + at : 0);
          for (unsigned k = 0; k < n; ++k, at += 48) {
            for (unsigned axis = 0; axis < 3; ++axis) {
              float lo = coord() - 3;
              real(at + 4*axis, lo);
              real(at + 16 + 4*axis, lo + float(rng() % 160) / 16);
            }
            put(at + 32, k + 1 < n ? kScratch + at + 48 : 0);
          }
        }
      }
      if (g_resample_source) {
        const uint32_t voice = 0x5000, dst = 0x7000;
        auto put = [&](uint32_t addr, uint32_t value) {
          value = __builtin_bswap32(value);
          std::memcpy(s.data() + addr, &value, 4);
        };
        auto real = [&](uint32_t addr, float value) {
          uint32_t word;
          std::memcpy(&word, &value, 4);
          put(addr, word);
        };
        const unsigned channels = rng() % 9, count = rng() % 129;
        in.r3.u64 = kScratch + voice;
        in.r4.u64 = kScratch + dst;
        in.r6.u64 = i % 13 || !count ? count : count - 1;
        in.r7.u64 = i % 15 ? rng() % 129 : 0;
        in.r8.u64 = i % 3 ? rng() % 32 : 0;
        put(voice + 8, kScratch + 0xa000);
        put(0xa000, i % 19 ? kScratch : 0);
        s[4] = channels;
        s[5] = count;
        s[6] = uint8_t(rng());
        real(voice + 28, i % 4 ? float(rng() % 1200) / 431.f : 1.f);
        real(voice + 32, i % 5 ? float(rng() % 100) / 61.f : 0.f);
        if (i % 67 == 0) real(voice + 32, std::numeric_limits<float>::quiet_NaN());
        if (i % 71 == 0) real(voice + 28, -0.75f);
        if (i % 83 == 0) real(voice + 28, std::numeric_limits<float>::infinity());
        put(dst + 64, channels);
        put(dst + 72, 160);
        for (unsigned ch = 0; ch < channels; ++ch) {
          put(dst + ch*4, kScratch + 0x10000 + 1024*ch);
          s[voice + 100 + ch] = rng() % 2;
          s[dst + 80 + ch] = rng() % 3;
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "adpcm_blocks") {
        const unsigned channels = i % 8;
        const unsigned blocks = 1 + rng() % 8;
        const unsigned stop = i % 3 ? blocks * channels : rng() % (blocks * channels + 1);
        const uint32_t state = 0x4000, data = 0x6000, pointers = 0x8000;
        in.r3.u64 = kScratch + state;
        in.r4.u64 = i % 9 == 0 ? 0 : blocks * 32 - rng() % 32;
        in.r5.u64 = kScratch + data;
        in.r6.u64 = blocks * channels * 18 - (channels && i % 5 == 0 ? 1 : 0);
        in.r7.u64 = kScratch + 0xb000;
        in.r8.u64 = i % 31 ? channels : channels + 1;
        in.r9.u64 = kScratch + pointers;
        in.r10.u64 = i % 13 ? blocks * 32 : 31;
        s[state] = channels;
        for (unsigned j = 0; j < channels; ++j) {
          uint32_t dest = __builtin_bswap32(kScratch + 0x10000 + j * 4096);
          std::memcpy(s.data() + pointers + 4*j, &dest, sizeof(dest));
        }
        if (std::getenv("NIER_VERIFY_TOL")) {  // diagnóstico: filtro ADX real (estável) e histórico de amostra de 16 bits
          auto w16 = [&](uint32_t at, int v) { s[at] = uint8_t(v >> 8); s[at + 1] = uint8_t(v); };
          w16(state + 8, 7334); w16(state + 10, -3349);
          for (unsigned j = 0; j < 8; ++j) for (unsigned k = 0; k < 2; ++k) {
            float f = float(int(rng() % 65536) - 32768) / 32768.f; uint32_t u; std::memcpy(&u, &f, 4); u = __builtin_bswap32(u);
            std::memcpy(s.data() + state + 44 + 8 * j + 4 * k, &u, 4);
          }
        }
        for (unsigned j = 0; j < channels * blocks; ++j) {
          s[data + 18*j] &= 0x7f;
          if (j == stop) s[data + 18*j] |= 0x80;
        }
      }
      if (spec.count("fixture") && spec["fixture"].kind == "mix_alias") {
        if (i % 4 == 1) in.r4.u64 = in.r3.u32;
        if (i % 4 == 2) in.r4.u64 = in.r3.u32 + 4;
        if (i % 4 == 3) in.r3.u64 = in.r4.u32 + 4;
      }
      if (spec.count("fixture") && spec["fixture"].kind == "string_table") {
        const size_t table = 0x8000 + rng() % 32, key = table + 2048;
        size_t cursor = table;
        std::vector<std::string> names;
        unsigned count = i % 11 ? 1 + rng() % 17 : 0;
        for (unsigned j = 0; j < count; ++j) {
          std::string name = "material_";
          name += std::string(1 + rng() % 40, char(1 + rng() % 255));
          if (j && j % 5 == 0) name = names.front();
          if (j == 0 && i % 13 == 0 && count > 1) name.clear();
          std::memcpy(s.data() + cursor, name.c_str(), name.size() + 1);
          cursor += name.size() + 1;
          names.push_back(name);
        }
        s[cursor] = s[cursor + 1] = 0;
        std::string needle = count ? names[rng() % count] : "absent";
        if (i % 4 == 1) needle += "x";
        if (i % 4 == 2 && !needle.empty()) needle.pop_back();
        if (i % 4 == 3) needle.clear();
        std::memcpy(s.data() + key, needle.c_str(), needle.size() + 1);
        in.r3.u64 = kScratch + table;
        in.r4.u64 = kScratch + key;
      }
      // Cada passo intermediário recebe um ponteiro válido para a área de teste.
      if (auto it = spec.find("fixture"); it != spec.end()) gravacao_fixture(it->second.kind, e.addr, i, rng, in, s, st);
      for (auto& [key, arg] : spec) {
        if (key.empty() || key[0] != '@') continue;
        std::vector<std::string> parts; size_t q = 1, dot;
        while ((dot = key.find('.', q)) != std::string::npos) { parts.push_back(key.substr(q, dot - q)); q = dot + 1; }
        parts.push_back(key.substr(q));
        uint32_t cur = parts[0] == "r13" ? kTls + 0x100 : gpr(in, atoi(parts[0].c_str() + 1))->u32;
        auto in_area = [&](uint32_t a, std::vector<uint8_t>*& v, uint32_t& off) {
          if (a >= kScratch && a + 4 <= kScratch + kScratchSize) { v = &s; off = a - kScratch; return true; }
          if (a >= kTls && a + 4 <= kTls + kTlsSize) { v = &t; off = a - kTls; return true; }
          return false; };
        bool okp = true;
        for (size_t k = 1; k < parts.size() && okp; ++k) {
          uint32_t addr = cur + (uint32_t)strtoul(parts[k].c_str(), nullptr, 0);
          std::vector<uint8_t>* v; uint32_t off;
          if (!in_area(addr, v, off)) { okp = false; break; }
          uint32_t val;
          if (k + 1 < parts.size()) val = scratch_ptr(rng, 16);
          else { bool fl; double fv; val = (uint32_t)gen_value(arg, rng, fl, fv); }
          uint32_t be = __builtin_bswap32(val); std::memcpy(&(*v)[off], &be, 4);
          cur = val;
        }
      }
      const bool trace = getenv("NIER_TRACE_TRIAL") && atoi(getenv("NIER_TRACE_TRIAL")) == i;
      if (trace) { fprintf(stderr, "TRACE trial %d: original\n", i); setenv("NIER_TRACE_NOW", "1", 1); }
      State a = run(e.orig, in, s, t, st);
      if (trace) fprintf(stderr, "TRACE original: faulted=%d fault=0x%llx calls=%zu r3=0x%llx\nTRACE reconstruída\n", a.faulted, (unsigned long long)a.fault, a.calls.size(), (unsigned long long)a.ctx.r3.u64);
      State b = run(e.decomp, in, s, t, st);
      if (trace) {
        if (const char* memory = getenv("NIER_TRACE_SCRATCH")) {
          const uint32_t address = uint32_t(strtoul(memory, nullptr, 0));
          if (address >= kScratch && address + 128 <= kScratch + kScratchSize) {
            for (int side = 0; side < 2; ++side) {
              const auto& bytes = side ? b.scratch : a.scratch;
              fprintf(stderr, "TRACE %s scratch 0x%08x:", side ? "reconstruída" : "original", address);
              for (int j = 0; j < 128; ++j) fprintf(stderr, "%s%02x", j % 4 ? "" : " ", bytes[address-kScratch+j]);
              fprintf(stderr, "\n");
            }
          }
        }
        fprintf(stderr, "TRACE reconstruída: faulted=%d fault=0x%llx calls=%zu r3=0x%llx\n", b.faulted, (unsigned long long)b.fault, b.calls.size(), (unsigned long long)b.ctx.r3.u64);
        for (int side = 0; side < 2; ++side) {
          const State& st = side ? b : a;
          for (size_t c = 0; c < st.calls.size() && c < 2; ++c) {
            fprintf(stderr, "TRACE %s chamada %zu -> 0x%08x r3..r8:", side ? "reconstruída" : "original", c, st.calls[c].target);
            for (int k = 0; k < 6; ++k) fprintf(stderr, " %llx", (unsigned long long)st.calls[c].r[k]);
            fprintf(stderr, " f1..f4:");
            for (int k = 0; k < 4; ++k) { double d; std::memcpy(&d, &st.calls[c].f[k], 8); fprintf(stderr, " %g", d); }
            fprintf(stderr, "\n");
          }
        }
        // NIER_TRACE_IMAGE=<addr guest hex>: 32 bytes da imagem nesse endereço após a execução original
        if (getenv("NIER_TRACE_IMAGE")) {
          const uint32_t ia = (uint32_t)strtoul(getenv("NIER_TRACE_IMAGE"), nullptr, 0);
          fprintf(stderr, "TRACE imagem original @0x%08x:", ia);
          for (int k = 0; k < 32; ++k) {
            const size_t off = ia - kImageBase + k, pg = off / kPage;
            const uint8_t* src = a.image_pages.count(pg) ? a.image_pages.at(pg).data() + off % kPage : g_pristine.data() + off;
            fprintf(stderr, "%s%02x", k % 4 ? "" : " ", *src);
          }
          fprintf(stderr, "\n");
        }
        // 8 palavras a partir do r3 de entrada, nos dois lados (quando aponta para a área de teste)
        if (in.r3.u32 >= kScratch && in.r3.u32 + 32 <= kScratch + kScratchSize) {
          for (int side = 0; side < 2; ++side) {
            const std::vector<uint8_t>& m = side ? b.scratch : a.scratch;
            fprintf(stderr, "TRACE %s @r3:", side ? "reconstruída" : "original");
            for (int k = 0; k < 8; ++k) { uint32_t w; std::memcpy(&w, &m[in.r3.u32 - kScratch + k * 4], 4); fprintf(stderr, " %08x", __builtin_bswap32(w)); }
            fprintf(stderr, "\n");
          }
        }
      }
      if (trace) unsetenv("NIER_TRACE_NOW");
      err = diff(a, b, callargs);
      if (err.empty()) {
        if (a.faulted) ++both_fault;
        else { ++ok; if (tm.inputs < time_inputs) tm = measure_time(e.orig, e.decomp, in, s, t, st, time_reps, tm); }
      }
      else {
        char regs[160];
        snprintf(regs, sizeof regs, " [entrada r3=0x%llx r4=0x%llx r5=0x%llx r6=0x%llx]",
                 (unsigned long long)in.r3.u64, (unsigned long long)in.r4.u64,
                 (unsigned long long)in.r5.u64, (unsigned long long)in.r6.u64);
        err = "tentativa " + std::to_string(i) + ": " + err + regs;
      }
    }
    const int min_ok = trials < 2000 ? trials / 4 : 500;
    const bool equal_pass = err.empty() && ok >= min_ok;
    // Gate de tempo: soma dos mínimos por entrada; reconstruída tem de ser <= original (× tolerância).
    const bool time_pass = tm.inputs > 0 && (double)tm.decomp_ns <= (double)tm.orig_ns * time_slack + time_abs * tm.inputs;
    const double ratio = tm.orig_ns ? (double)tm.decomp_ns / (double)tm.orig_ns : 0.0;
    bool pass = equal_pass && time_pass;
    if (!pass) ++bad;
    if (err.empty() && !equal_pass) err = "poucas tentativas executaram sem falha de acesso";
    else if (equal_pass && !time_pass) {
      char tb[160];
      snprintf(tb, sizeof tb, "mais lenta que a tradução: reconstruída %.0f ns vs original %.0f ns por entrada (x%.2f)",
               (double)tm.decomp_ns / std::max(tm.inputs, 1), (double)tm.orig_ns / std::max(tm.inputs, 1), ratio);
      err = tb;
    }
    fprintf(out, "%s{\"name\":\"%s\",\"address\":\"0x%08X\",\"file\":\"%s\",\"pass\":%s,\"equal\":%d,\"both_faulted\":%d,"
           "\"time_inputs\":%d,\"orig_ns\":%.1f,\"decomp_ns\":%.1f,\"time_ratio\":%.3f,\"time_pass\":%s,\"error\":\"%s\"}",
           first ? "" : ",\n", e.name, e.addr, e.file, pass ? "true" : "false", ok, both_fault,
           tm.inputs, (double)tm.orig_ns / std::max(tm.inputs, 1), (double)tm.decomp_ns / std::max(tm.inputs, 1), ratio,
           time_pass ? "true" : "false", err.c_str());
    first = false; fflush(out);
  }
  fprintf(out, "\n],\"failed\":%d}\n", bad);
  fclose(out);
  return bad ? 1 : 0;
}
