// Prioridade das threads críticas no Aquário (4 Cortex-A35). Medido na vila (29/11): a thread de lógica do jogo
// usa ~71 % de um núcleo e perdia ~19 % esperando vaga, preemptada por threads que não seguram o quadro.
// Uma vigia lê o tempo de CPU de cada XThread a cada 2 s: a mais ocupada (lógica) recebe NIER_GAME_NICE e as
// demais ficam como estão; o desenho e o render pedem NIER_DRAW_NICE por conta própria (renderer.cpp). NIER_GAME_CORE=1 ainda reserva um núcleo para a lógica.
#include <dirent.h>
#include <sched.h>
#ifndef SCHED_RESET_ON_FORK
#define SCHED_RESET_ON_FORK 0x40000000
#endif
#include <sys/resource.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>
extern std::atomic<int> nier_mixer_tid;  // audio_clock.cpp
extern std::atomic<int> nier_logic_tid;  // timing_probe.cpp: a thread que atualiza o relógio do jogo
__attribute__((weak)) std::atomic<int> nier_draw_tids[4];  // renderer.cpp: as threads de desenho, com prioridade própria
namespace {
int Setting(const char* n, int d) { const char* v = std::getenv(n); return v && *v ? std::atoi(v) : d; }
bool Read(int tid, std::string& name, unsigned long long& cpu) {
  char p[64]; std::snprintf(p, sizeof p, "/proc/self/task/%d/stat", tid);
  std::ifstream f(p); std::string s; if (!std::getline(f, s)) return false;
  const size_t a = s.find('('), b = s.rfind(')');
  if (a == std::string::npos || b == std::string::npos) return false;
  name = s.substr(a + 1, b - a - 1);
  unsigned long long u = 0, k = 0;
  if (std::sscanf(s.c_str() + b + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &u, &k) != 2) return false;
  cpu = u + k; return true;
}
struct Policy {
  Policy() {
    const int game = Setting("NIER_GAME_NICE", 0), draw = Setting("NIER_DRAW_NICE", 0), core = Setting("NIER_GAME_CORE", 0), light = Setting("NIER_LIGHT_NICE", 0);
    if (!game && !draw && !core) return;
    std::thread([=] {
      pthread_setname_np(pthread_self(), "nier-prioridade");
      std::map<int, unsigned long long> last; std::map<int, int> given; int logic = 0, rival = 0, wins = 0;
      // NIER_LOGIC_DECLARED=0 volta à escolha por uso de CPU (demorava de 4 a 8 s e errava de thread na troca de cena).
      const bool declaredOn = Setting("NIER_LOGIC_DECLARED", 1) != 0; int tick = 0;
      const int fifo = Setting("NIER_FIFO", 0); std::map<int, int> rtGiven; int rtLogic = 0;
      for (;;) {
        // Com o papel declarado a vigia olha a cada 250 ms (só um load atômico) e faz a varredura completa a cada 2 s.
        std::this_thread::sleep_for(std::chrono::milliseconds(declaredOn ? 250 : 2000));
        const int mixer = nier_mixer_tid.load(); int top = 0; unsigned long long topCpu = 0, logicCpu = 0;
        auto give = [&](int t, int n) { if ((!given.count(t) || given[t] != n) && !setpriority(PRIO_PROCESS, id_t(t), n)) given[t] = n; };
        const int declared = declaredOn ? nier_logic_tid.load() : 0;
        if (game && declared && declared != logic) {
          if (logic) give(logic, 0);
          give(declared, game); logic = declared;
          std::fprintf(stderr, "[nier-prioridade] lógica declarada: thread %d, mixagem: thread %d\n", declared, mixer);
        }
        // NIER_FIFO (bits): 1 lógica, 2 mixagem, 4 desenho. Tempo real leva a thread pronta a um núcleo livre na hora; no CFS a
        // lógica ficava ~4,5 ms por quadro na fila, parte dela com núcleo ocioso (ftrace de 29/11).
        if (fifo && declared) {
          auto rt = [&](int t, int prio) {
            if (!t || rtGiven[t] == prio) return;
            sched_param sp{}; sp.sched_priority = prio;
            if (!sched_setscheduler(t, SCHED_FIFO | SCHED_RESET_ON_FORK, &sp)) std::fprintf(stderr, "[nier-prioridade] FIFO %d: thread %d\n", prio, t);
            rtGiven[t] = prio;
          };
          // Trocou de thread de lógica: a antiga volta ao escalonador normal (senão acumula tempo real).
          if (fifo & 1 && rtLogic && rtLogic != declared) { sched_param sp{}; sched_setscheduler(rtLogic, SCHED_OTHER, &sp); rtGiven.erase(rtLogic); }
          if (fifo & 1) rt(rtLogic = declared, 2);
          if (fifo & 2) rt(mixer, 3);
          if (fifo & 4) for (auto& d : nier_draw_tids) rt(d.load(), 1);
        }
        if (declaredOn && (++tick & 7)) continue;
        std::vector<int> all;
        if (DIR* d = opendir("/proc/self/task")) {
          while (dirent* e = readdir(d)) {
            const int tid = std::atoi(e->d_name); std::string name; unsigned long long cpu = 0;
            if (!tid || !Read(tid, name, cpu)) continue;
            all.push_back(tid);
            auto it = last.find(tid); const bool known = it != last.end(); const unsigned long long delta = known ? cpu - it->second : 0; last[tid] = cpu;
            // A mixagem (papel certo, vem do gancho) nunca disputa o posto de lógica: antes as duas trocavam de lugar.
            if (tid == mixer) { if (light) give(tid, light); continue; }
            if (std::find(std::begin(nier_draw_tids), std::end(nier_draw_tids), tid) != std::end(nier_draw_tids)) { if (tid == logic) logic = 0; continue; }
            // Quem já pediu prioridade própria (desenho, render) fica como está.
            if (!given.count(tid) && getpriority(PRIO_PROCESS, id_t(tid)) != 0) continue;
            if (known && name.rfind("XThread", 0) == 0) { if (tid == logic) logicCpu = delta; else if (delta > topCpu) { topCpu = delta; top = tid; } }
            if (tid == logic) continue;
            const bool urgent = name.rfind("XThread", 0) == 0 || name.rfind("Audio", 0) == 0 || name.rfind("SDLAudio", 0) == 0 || name.rfind("Pulse", 0) == 0 || name.rfind("Main XThread", 0) == 0 || name.rfind("GPU VSync", 0) == 0;
            if (!light || !urgent || !known) continue;
            if (delta <= 30) give(tid, light);          // leve (< 15 % de um núcleo): passa na frente
            else if (delta > 60 && given.count(tid)) give(tid, 0);  // ficou pesada: volta ao normal
          }
          closedir(d);
        }
        // A lógica é a mais pesada (> 50 % de um núcleo, 1,5x a atual) por três janelas; quem sai volta ao normal (0).
        if (game && !declared && top && topCpu > 100 && topCpu * 2 > logicCpu * 3) {
          wins = top == rival ? wins + 1 : 1; rival = top;
          if (wins >= (logic ? 4 : 2)) {
            if (logic) give(logic, 0);
            give(top, game); logic = top; wins = 0;
            std::fprintf(stderr, "[nier-prioridade] lógica: thread %d (%llu/200), mixagem: thread %d\n", top, topCpu, mixer);
          }
        } else wins = 0;
        if (logic && core) {
          cpu_set_t others, mine; CPU_ZERO(&others); CPU_ZERO(&mine);
          for (int c = 0; c < 3; ++c) CPU_SET(c, &others);
          CPU_SET(3, &mine);
          for (int t : all) sched_setaffinity(t, sizeof(cpu_set_t), t == logic ? &mine : &others);
        }
      }
    }).detach();
  }
} policy;
}
