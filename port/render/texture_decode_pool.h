#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

namespace nier::xenos {

// One decode at a time. The renderer owns one slice and waits for the other
// two before uploading the image. Workers write disjoint rows of that image.
class TextureDecodePool {
  using Decode = std::function<void(uint32_t, uint32_t)>;
  std::mutex dispatch_, mutex_;
  std::condition_variable ready_, finished_;
  const Decode* decode_ = nullptr;
  uint32_t rows_ = 0;
  uint64_t generation_ = 0;
  unsigned remaining_ = 0;
  bool stop_ = false;
  std::array<std::thread, 2> workers_;

  void Worker(unsigned slice) {
    uint64_t seen = 0;
    std::unique_lock lock(mutex_);
    for (;;) {
      ready_.wait(lock, [&] { return stop_ || seen != generation_; });
      if (stop_) return;
      seen = generation_;
      const auto* decode = decode_;
      const uint32_t begin = rows_ * slice / 3, end = rows_ * (slice + 1) / 3;
      lock.unlock();
      (*decode)(begin, end);
      lock.lock();
      if (--remaining_ == 0) finished_.notify_one();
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
        workers_[i] = std::thread([this, i] { Worker(i + 1); });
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
      remaining_ = 2;
      ++generation_;
    }
    ready_.notify_all();
    decode(0, rows / 3);
    std::unique_lock lock(mutex_);
    finished_.wait(lock, [&] { return remaining_ == 0; });
    decode_ = nullptr;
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
