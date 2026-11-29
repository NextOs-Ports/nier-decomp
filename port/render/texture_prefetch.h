// Adianta a decodificação de texturas novas (NIER_TEX_PREFETCH=1): a thread do jogo, ao gravar o desenho, entrega a
// fetch constant ainda não vista; uma thread auxiliar decodifica enquanto o quadro anterior é reproduzido. A thread de
// desenho só usa o resultado se a assinatura do conteúdo, calculada por ela na hora, for a mesma que a auxiliar leu antes
// de decodificar; senão decodifica como sempre. Mesmos pixels, nenhum material atrasado na tela.
#pragma once
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <array>
#include <chrono>
#include <cstdlib>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "xenos_texture.h"

namespace nier::prefetch {

struct Key {
  uint32_t w[6];
  bool operator==(const Key&) const = default;
};
struct KeyHash {
  size_t operator()(const Key& k) const { uint64_t h = 1469598103934665603ull; for (uint32_t v : k.w) h = (h ^ v) * 1099511628211ull; return size_t(h ^ (h >> 29)); }
};
// Só o que muda os pixels: filtro, grampeamento e LOD da fetch constant não entram.
inline Key KeyOf(const xenos::TextureFetch& t) {
  return {{t.base, t.format | t.endian << 6 | uint32_t(t.tiled) << 8 | uint32_t(t.packedMips) << 9 | t.dimension << 10 | t.swizzle << 12,
           t.width | t.height << 16, t.pitch, t.mipBase, uint32_t(t.minMip) | uint32_t(t.maxMip) << 8}};
}
struct Result {
  uint64_t base = 0, full = 0;           // assinatura só do nível 0 e com os mips do jogo
  unsigned mipCount = 0;
  bool level0 = false, mipsOk = false;
  std::vector<uint8_t> rgba;
  std::vector<xenos::MipPixels> mips;
  size_t Bytes() const { size_t n = rgba.size(); for (auto& m : mips) n += m.rgba.size(); return n; }
};
using SignatureFn = uint64_t (*)(uint32_t base, uint32_t span);

class Prefetcher {
 public:
  uint64_t used = 0, stale = 0, inlineDone = 0, waited = 0;  // só a thread de desenho escreve
  static constexpr size_t kMaxJobs = 256;
  const size_t maxBytes = (std::getenv("NIER_TEX_PREFETCH_MB") ? size_t(std::atoi(std::getenv("NIER_TEX_PREFETCH_MB"))) : 48u) << 20;

  Prefetcher(xenos::Reader read, SignatureFn sign) : read_(read), sign_(sign) { std::thread([this] { Work(); }).detach(); }

  // Thread do jogo. A fila cheia descarta o pedido: a thread de desenho decodifica sozinha.
  void Ask(const xenos::TextureFetch& t) {
    const Key k = KeyOf(t);
    {
      std::lock_guard lk(m_);
      if (jobs_.size() >= kMaxJobs || jobs_.count(k)) return;
      auto job = std::make_shared<Job>(); job->t = t; job->born = now_;
      jobs_.emplace(k, job); queue_.push_back(k);
    }
    cv_.notify_one();
  }
  // Thread de desenho. Nulo = decodifique você (não pedido, ainda na fila ou conteúdo mudou).
  std::shared_ptr<Result> Take(const xenos::TextureFetch& t, uint64_t sig, unsigned mipCount) {
    const Key k = KeyOf(t);
    std::shared_ptr<Job> job;
    {
      std::unique_lock lk(m_);
      auto it = jobs_.find(k);
      if (it == jobs_.end()) return nullptr;
      job = it->second;
      if (job->state == State::Queued) { jobs_.erase(it); ++inlineDone; return nullptr; }  // a auxiliar ainda não pegou
      if (job->state == State::Running) { ++waited; done_.wait(lk, [&] { return job->state == State::Done; }); }
      jobs_.erase(k); bytes_ -= std::min(bytes_, job->result ? job->result->Bytes() : 0);
    }
    auto r = std::move(job->result);
    const bool match = r && r->level0 && (mipCount ? (r->mipsOk && r->mipCount == mipCount && r->full == sig) : r->base == sig);
    if (!match) { ++stale; return nullptr; }
    ++used;
    return r;
  }
  // Uma vez por quadro: esquece o que ninguém buscou em 90 quadros.
  void Frame() {
    std::lock_guard lk(m_);
    if ((++now_ & 15) != 0) return;
    for (auto it = jobs_.begin(); it != jobs_.end();)
      if (it->second->state != State::Running && now_ - it->second->born > 90) { if (it->second->result) bytes_ -= std::min(bytes_, it->second->result->Bytes()); it = jobs_.erase(it); }
      else ++it;
  }
  void Drain() { std::unique_lock lk(m_); done_.wait(lk, [&] { return queue_.empty() && !running_; }); }  // bancada

 private:
  enum class State : uint8_t { Queued, Running, Done };
  struct Job { xenos::TextureFetch t; State state = State::Queued; uint64_t born = 0; std::shared_ptr<Result> result; };

  void Work() {
    setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 3);
    for (;;) {
      std::shared_ptr<Job> job;
      {
        std::unique_lock lk(m_);
        cv_.wait(lk, [&] { return !queue_.empty(); });
        const Key k = queue_.front(); queue_.pop_front();
        auto it = jobs_.find(k);
        if (it == jobs_.end() || it->second->state != State::Queued) { if (queue_.empty()) done_.notify_all(); continue; }
        if (bytes_ > maxBytes) { jobs_.erase(it); if (queue_.empty()) done_.notify_all(); continue; }
        job = it->second; job->state = State::Running; running_ = true;
      }
      auto r = std::make_shared<Result>();
      Decode(job->t, *r);
      {
        std::lock_guard lk(m_);
        job->result = r; job->state = State::Done; running_ = false;
        bytes_ += r->Bytes();
      }
      done_.notify_all();
    }
  }
  void Decode(const xenos::TextureFetch& t, Result& r) {
    const uint32_t bpe = xenos::BytesPerElement(t.format);
    const bool block = xenos::Block(t.format);
    const uint32_t bw = block ? (t.width + 3) / 4 : t.width, bh = block ? (t.height + 3) / 4 : t.height;
    const uint32_t pitchE = std::max(block ? t.pitch / 4 : t.pitch, bw);
    uint32_t span = ((pitchE + 31) & ~31u) * ((bh + 31) & ~31u) * bpe;
    if (t.tiled) span = std::max(4096u, span);
    r.base = r.full = sign_(t.base, span);
    xenos::MipRegion regions[13];
    r.mipCount = xenos::SquareBcMips(t, regions);
    uint32_t previous = 0;
    for (unsigned i = 0; i < r.mipCount; ++i) {
      if (i && regions[i].fetch.base == previous) continue;
      r.full = r.full * 1099511628211ull ^ sign_(regions[i].fetch.base, regions[i].bytes);
      previous = regions[i].fetch.base;
    }
    r.level0 = xenos::DecodeLevel0(read_, t, r.rgba);
    if (!r.level0) return;
    r.mipsOk = r.mipCount > 0;
    for (unsigned i = 0; i < r.mipCount && r.mipsOk; ++i) {
      auto& m = r.mips.emplace_back();
      m.width = regions[i].fetch.width; m.height = regions[i].fetch.height;
      r.mipsOk = xenos::DecodeLevelAt(read_, regions[i].fetch, regions[i].x, regions[i].y, m.rgba);
    }
  }

  xenos::Reader read_; SignatureFn sign_;
  std::mutex m_; std::condition_variable cv_, done_;
  std::deque<Key> queue_; std::unordered_map<Key, std::shared_ptr<Job>, KeyHash> jobs_;
  size_t bytes_ = 0; uint64_t now_ = 0; bool running_ = false;
};

}  // namespace nier::prefetch
