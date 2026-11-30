#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

namespace nier::xenos {

// One decode at a time. The renderer and two workers claim small row ranges
// from a shared counter, so a worker that the scheduler keeps off the CPU (the
// game logic and the audio run above it) never holds a fixed third of the
// image: the renderer takes what is left and waits only for claimed ranges.
class TextureDecodePool {
  using Decode = std::function<void(uint32_t, uint32_t)>;
  std::mutex dispatch_, mutex_;
  std::condition_variable ready_, finished_;
  const Decode* decode_ = nullptr;
  uint32_t rows_ = 0;
  uint64_t generation_ = 0;
  unsigned active_ = 0;
  std::atomic<uint32_t> next_{0};
  bool stop_ = false;
  std::array<std::thread, 2> workers_;

  static constexpr uint32_t kRows = 4;
  void Claim(const Decode& decode) {
    for (;;) {
      const uint32_t begin = next_.fetch_add(kRows, std::memory_order_relaxed);
      if (begin >= rows_) return;
      decode(begin, std::min(begin + kRows, rows_));
    }
  }

  void Worker() {
    uint64_t seen = 0;
    std::unique_lock lock(mutex_);
    for (;;) {
      ready_.wait(lock, [&] { return stop_ || seen != generation_; });
      if (stop_) return;
      seen = generation_;
      const auto* decode = decode_;
      if (!decode) continue;  // acordou depois do fim: a imagem já está pronta
      ++active_;
      lock.unlock();
      Claim(*decode);
      lock.lock();
      if (--active_ == 0) finished_.notify_one();
    }
  }

  void Stop() {
    {
      std::lock_guard lock(mutex_);
      stop_ = true;
    }
    ready_.notify_all();
    for (auto& worker : workers_)
      if (worker.joinable()) worker.join();
  }

 public:
  TextureDecodePool() {
    try {
      for (unsigned i = 0; i < workers_.size(); ++i)
        workers_[i] = std::thread([this] { Worker(); });
    } catch (const std::system_error&) {
      Stop();
    }
  }
  ~TextureDecodePool() { Stop(); }

  void Run(uint32_t rows, const Decode& decode) {
    if (!workers_[1].joinable()) {
      decode(0, rows);
      return;
    }
    std::lock_guard dispatchLock(dispatch_);
    {
      std::lock_guard lock(mutex_);
      decode_ = &decode;
      rows_ = rows;
      next_.store(0, std::memory_order_relaxed);
      ++generation_;
    }
    ready_.notify_all();
    Claim(decode);
    std::unique_lock lock(mutex_);
    decode_ = nullptr;  // quem acordar daqui em diante não entra
    finished_.wait(lock, [&] { return active_ == 0; });
  }
};

inline bool ParallelTextureDecode() {
  static const bool enabled = [] {
    const char* value = std::getenv("NIER_TEX_PARALLEL");
    return !value || std::strcmp(value, "0") != 0;
  }();
  return enabled;
}

inline TextureDecodePool& TextureDecoders() {
  static TextureDecodePool pool;
  return pool;
}

}  // namespace nier::xenos
