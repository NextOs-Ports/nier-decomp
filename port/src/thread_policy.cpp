// Prioridade das threads críticas no Aquário (4 Cortex-A35). Medido na vila (29/11): a thread de lógica do jogo
// usa ~71 % de um núcleo e perdia ~19 % esperando vaga, preemptada por threads que não seguram o quadro.
// Uma vigia lê o tempo de CPU de cada XThread a cada 2 s: a mais ocupada (lógica) recebe NIER_GAME_NICE e as
// demais ficam como estão; o desenho e o render pedem NIER_DRAW_NICE por conta própria (renderer.cpp). NIER_GAME_CORE=1 ainda reserva um núcleo para a lógica.
#include <dirent.h>
#include <sched.h>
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
    const int rt = Setting("NIER_GAME_RT", 0), game = Setting("NIER_GAME_NICE", 0), draw = Setting("NIER_DRAW_NICE", 0), core = Setting("NIER_GAME_CORE", 0), light = Setting("NIER_LIGHT_NICE", 0);
    if (!game && !draw && !core && !rt) return;
    std::thread([=] {
      pthread_setname_np(pthread_self(), "nier-prioridade");
      std::map<int, unsigned long long> last; std::map<int, int> given; int logic = 0, rival = 0, wins = 0, rtLogic = 0, rtMixer = 0;
      for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        const int mixer = nier_mixer_tid.load(); int top = 0; unsigned long long topCpu = 0, logicCpu = 0;
        auto give = [&](int t, int n) { if ((!given.count(t) || given[t] != n) && !setpriority(PRIO_PROCESS, id_t(t), n)) given[t] = n; };
        std::vector<int> all;
        if (DIR* d = opendir("/proc/self/task")) {
          while (dirent* e = readdir(d)) {
            const int tid = std::atoi(e->d_name); std::string name; unsigned long long cpu = 0;
            if (!tid || !Read(tid, name, cpu)) continue;
            all.push_back(tid);
            auto it = last.find(tid); const bool known = it != last.end(); const unsigned long long delta = known ? cpu - it->second : 0; last[tid] = cpu;
            // A mixagem (papel certo, vem do gancho) nunca disputa o posto de lógica: antes as duas trocavam de lugar.
            if (tid == mixer) {
              if (light) give(tid, light);
              // Com a lógica em tempo real, a mixagem fica um degrau acima: as duas se espalham pelos núcleos (o
              // agendador de tempo real migra na hora) e o som nunca espera atrás da lógica.
              if (rt && rtMixer != tid) { sched_param one{}; one.sched_priority = 2; if (!sched_setscheduler(tid, SCHED_FIFO, &one)) rtMixer = tid; }
              continue;
            }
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
        if (game && top && topCpu > 100 && topCpu * 2 > logicCpu * 3) {
          wins = top == rival ? wins + 1 : 1; rival = top;
          if (wins >= (logic ? 4 : 2)) {
            if (logic) give(logic, 0);
            give(top, game); logic = top; wins = 0;
            std::fprintf(stderr, "[nier-prioridade] lógica: thread %d (%llu/200), mixagem: thread %d\n", top, topCpu, mixer);
          }
        } else wins = 0;
        if (rt && logic && rtLogic != logic) {
          sched_param none{}, one{}; one.sched_priority = 1;
          if (rtLogic) sched_setscheduler(rtLogic, SCHED_OTHER, &none);
          if (!sched_setscheduler(logic, SCHED_FIFO, &one)) rtLogic = logic;
        }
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
