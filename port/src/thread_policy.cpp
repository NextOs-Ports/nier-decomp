// Prioridade das threads críticas no Aquário (4 Cortex-A35). Medido na vila (29/11): a thread de lógica do jogo
// usa ~71 % de um núcleo e perdia ~19 % esperando vaga, preemptada por threads que não seguram o quadro.
// Uma vigia lê o tempo de CPU de cada XThread a cada 2 s: a mais ocupada (lógica) recebe NIER_GAME_NICE e as
// demais ficam como estão; o desenho e o render pedem NIER_DRAW_NICE por conta própria (renderer.cpp). NIER_GAME_CORE=1 ainda reserva um núcleo para a lógica.
#include <dirent.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>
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
      std::map<int, unsigned long long> last; std::map<int, int> votes; int gameTid = 0, rtTid = 0; std::map<int, int> given;
      for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        std::vector<std::pair<unsigned long long, int>> top; std::vector<int> all;
        if (DIR* d = opendir("/proc/self/task")) {
          while (dirent* e = readdir(d)) {
            const int tid = std::atoi(e->d_name); std::string name; unsigned long long cpu = 0;
            if (!tid || !Read(tid, name, cpu)) continue;
            all.push_back(tid);
            auto it = last.find(tid); const bool known = it != last.end(); const unsigned long long delta = known ? cpu - it->second : 0; last[tid] = cpu;
            // Quem já pediu prioridade própria (mixagem de áudio) fica como está e não entra na disputa.
            if (!given.count(tid) && tid != rtTid && getpriority(PRIO_PROCESS, id_t(tid)) != 0) continue;
            // Leves e urgentes (cadeia de áudio, entrada, Main, vsync: < 15 % de um núcleo) passam na frente das pesadas:
            // sem isso o desenho com prioridade atrasava a entrega de som (224 cortes em 22 s na vila).
            const bool urgent = name.rfind("XThread", 0) == 0 || name.rfind("Audio", 0) == 0 || name.rfind("SDLAudio", 0) == 0 || name.rfind("Pulse", 0) == 0 || name.rfind("Main XThread", 0) == 0 || name.rfind("GPU VSync", 0) == 0;
            if (light && urgent && known && delta <= 30 && tid != gameTid && (!given.count(tid) || given[tid] == light)) {
              if (!given.count(tid) && !setpriority(PRIO_PROCESS, id_t(tid), light)) given[tid] = light;
              if (delta <= 30) continue;
            }
            if (name.rfind("XThread", 0) == 0 && delta > 40) top.push_back({delta, tid});  // > 20 % de um núcleo
          }
          closedir(d);
        }
        std::sort(top.rbegin(), top.rend());
        if (top.empty()) continue;
        for (auto& [t, v] : votes) v = std::max(0, v - 1);
        if ((votes[top[0].second] += 2) < 4) continue;  // estável por alguns segundos
        if (gameTid && top[0].second != gameTid) { unsigned long long mine = 0; for (auto& t : top) if (t.second == gameTid) mine = t.first; if (top[0].first * 2 < mine * 3) { top.erase(std::find_if(top.begin(), top.end(), [&](auto& t) { return t.second == gameTid; })); top.insert(top.begin(), {mine, gameTid}); } }
        const int tid = top[0].second;
        auto give = [&](int t, int n) { if (n && (!given.count(t) || given[t] != n)) { if (!setpriority(PRIO_PROCESS, id_t(t), n)) given[t] = n; } };
        if (tid != gameTid) {
          if (gameTid) give(gameTid, -1);
          gameTid = tid; std::fprintf(stderr, "[nier-prioridade] lógica do jogo: thread %d (%llu/200 ticks)\n", tid, top[0].first);
        }
        give(tid, game);
        if (rt && rtTid != tid) {  // a menos urgente das de tempo real: só o áudio e o kernel passam na frente
          sched_param none{}, one{}; one.sched_priority = 1;
          if (rtTid) sched_setscheduler(rtTid, SCHED_OTHER, &none);
          if (!sched_setscheduler(tid, SCHED_FIFO, &one)) rtTid = tid;
        }
        if (core) {
          cpu_set_t others, mine; CPU_ZERO(&others); CPU_ZERO(&mine);
          for (int c = 0; c < 3; ++c) CPU_SET(c, &others);
          CPU_SET(3, &mine);
          for (int t : all) sched_setaffinity(t, sizeof(cpu_set_t), t == tid ? &mine : &others);
        }
      }
    }).detach();
  }
} policy;
}
