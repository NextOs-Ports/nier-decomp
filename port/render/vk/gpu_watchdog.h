// Prazo das esperas pela GPU. Uma chamada marcada que não volta no prazo encerra o jogo com registro, em vez de
// deixar a imagem parada com o som tocando (congelamento de 29/11/2026, evidence/jit-mali-20261129.md).
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

namespace nxgl {

class GpuWatchdog {
 public:
  // Um lugar por thread que fala com a GPU: desenho e troca de tela.
  enum Place : unsigned { kRender, kFlip, kPlaces };
  using Expired = std::function<void(const char* what, double seconds)>;

  // O prazo é contado em batidas da própria thread de vigia, não em relógio: com o processo parado (SIGSTOP do menu
  // ou de laboratório) as batidas também param, e voltar de uma pausa não é tratado como GPU travada.
  void Start(double seconds, Expired expired, std::chrono::milliseconds beat = std::chrono::milliseconds(250)) {
    if (seconds <= 0 || thread_.joinable()) return;
    beat_ = beat; expired_ = std::move(expired);
    limit_ = std::max(2u, unsigned(seconds * 1000.0 / double(beat.count())));
    try { thread_ = std::thread([this] { Run(); }); }
    catch (const std::system_error& e) { std::fprintf(stderr, "[nxgl] vigia da GPU não abriu: %s\n", e.what()); }
  }
  void Stop() {
    { std::lock_guard lock(mutex_); stop_ = true; }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
  }
  ~GpuWatchdog() { Stop(); }

  struct Spot { std::atomic<const char*> what{nullptr}; std::atomic<unsigned> serial{0}; };
  class Guard {
   public:
    Guard(GpuWatchdog& dog, Place place, const char* what) : spot_(dog.spots_[place]) {
      spot_.serial.fetch_add(1, std::memory_order_relaxed);
      spot_.what.store(what, std::memory_order_release);
    }
    ~Guard() { spot_.what.store(nullptr, std::memory_order_release); }
    Guard(const Guard&) = delete;
   private:
    Spot& spot_;
  };

 private:
  void Run() {
    unsigned count[kPlaces] = {}, seen[kPlaces] = {};
    std::unique_lock lock(mutex_);
    for (;;) {
      if (wake_.wait_for(lock, beat_, [&] { return stop_; })) return;
      for (unsigned i = 0; i < kPlaces; ++i) {
        const char* what = spots_[i].what.load(std::memory_order_acquire);
        const unsigned serial = spots_[i].serial.load(std::memory_order_relaxed);
        if (!what || serial != seen[i]) { seen[i] = serial; count[i] = 0; continue; }
        if (++count[i] < limit_) continue;
        lock.unlock();
        expired_(what, double(limit_) * double(beat_.count()) / 1000.0);
        lock.lock();
        count[i] = 0;
      }
    }
  }
  std::array<Spot, kPlaces> spots_{};
  std::chrono::milliseconds beat_{250};
  unsigned limit_ = 0;
  Expired expired_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_ = false;
  std::thread thread_;
};

// O vigia do processo: desenho (nxgl_vk.cpp) e troca de tela (nxgl_display_drm.cpp).
inline GpuWatchdog& Watchdog() { static GpuWatchdog dog; return dog; }

}  // namespace nxgl
