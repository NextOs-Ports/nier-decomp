// Vigia da GPU: chamada curta não dispara, chamada presa dispara com o nome certo, várias curtas seguidas não somam,
// e um processo parado (SIGSTOP) por mais que o prazo não dispara ao voltar.
#include "../port/render/vk/gpu_watchdog.h"
#include <atomic>
#include <csignal>
#include <cstring>
#include <unistd.h>
#include <sys/wait.h>
using namespace std::chrono_literals;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FALHOU linha %d: %s\n", __LINE__, #x); _exit(1); } } while (0)
int main() {
  std::atomic<int> fired{0}; std::atomic<const char*> name{nullptr};
  nxgl::GpuWatchdog d;
  d.Start(0.2, [&](const char* w, double) { name = w; ++fired; }, 20ms);
  { nxgl::GpuWatchdog::Guard g(d, d.kRender, "curta"); std::this_thread::sleep_for(60ms); }
  CHECK(fired == 0);
  for (int i = 0; i < 20; ++i) { nxgl::GpuWatchdog::Guard g(d, d.kRender, "seguidas"); std::this_thread::sleep_for(30ms); }
  CHECK(fired == 0);
  std::this_thread::sleep_for(400ms);
  CHECK(fired == 0);  // fora de chamada nunca dispara
  { nxgl::GpuWatchdog::Guard g(d, d.kFlip, "presa"); std::this_thread::sleep_for(350ms); }
  CHECK(fired == 1 && !std::strcmp(name, "presa"));
  pid_t pid = fork();
  if (!pid) {
    nxgl::GpuWatchdog e; e.Start(0.4, [](const char*, double) { _exit(9); }, 20ms);
    { nxgl::GpuWatchdog::Guard g(e, e.kRender, "parado"); std::this_thread::sleep_for(150ms); raise(SIGSTOP); }
    _exit(0);
  }
  int st; waitpid(pid, &st, WUNTRACED); CHECK(WIFSTOPPED(st));
  std::this_thread::sleep_for(900ms); kill(pid, SIGCONT);
  waitpid(pid, &st, 0); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
  nxgl::GpuWatchdog off; off.Start(0, nullptr); { nxgl::GpuWatchdog::Guard g(off, off.kRender, "desligado"); }
  std::puts("gpu_watchdog OK");
}
