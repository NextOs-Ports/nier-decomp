// Só na build instrumentada (NIER_PGO=generate): grava o perfil após NIER_PGO_DUMP_S segundos,
// porque a rodada de medição termina por tempo e não passa pela saída normal.
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <thread>
extern "C" int __llvm_profile_write_file(void);
namespace {
struct Dump {
  Dump() {
    const char* s = std::getenv("NIER_PGO_DUMP_S");
    if (!s) return;
    std::thread([n = std::atoi(s)] {
      std::this_thread::sleep_for(std::chrono::seconds(n));
      std::fprintf(stderr, "[nier-pgo] perfil gravado: %d\n", __llvm_profile_write_file());
    }).detach();
  }
} dump;
}
