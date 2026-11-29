// Immutable guest vertex/index snapshots. CPU cache is owned by the recording thread.
#pragma once
#include "shader_runtime.h"
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
namespace nier::render::buffers {
// Palavra de 32 bits como a GPU a vê, com o endian da fetch constant (0 nenhum, 1 8in16, 2 8in32, 3 16in32).
inline uint32_t GpuWord(const uint8_t* p, uint32_t endian) {
  uint32_t w; std::memcpy(&w, p, 4);
  switch (endian) {
    case 1: return ((w & 0x00FF00FFu) << 8) | ((w >> 8) & 0x00FF00FFu);
    case 2: return __builtin_bswap32(w);
    case 3: return (w << 16) | (w >> 16);
    default: return w;
  }
}
inline float Half(uint16_t h) {
  uint32_t s = uint32_t(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023, f;
  if (!e) { if (!m) f = s; else { e = 127 - 14; while (!(m & 1024)) { m <<= 1; --e; } m &= 1023; f = s | e << 23 | m << 13; } }
  else if (e == 31) f = s | 0x7F800000u | m << 13;
  else f = s | (e + 112) << 23 | m << 13;
  float v; std::memcpy(&v, &f, 4); return v;
}
inline float Component(uint32_t raw, int bits, const VertexInput& in, float scale) {
  float v;
  if (in.isSigned) {
    int32_t x = int32_t(raw << (32 - bits)) >> (32 - bits);
    v = in.isInteger ? float(x) : std::max(float(x) / float((1u << (bits - 1)) - 1), -1.0f);
  } else {
    v = in.isInteger ? float(raw) : float(raw) / float((bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1));
  }
  return v * scale;
}
// Converte `count` vértices a partir de `first` para float4 (x, y, z, w; ausentes = 0,0,0,1).
inline bool ConvertInput(const VertexInput& in, const uint8_t* base, uint32_t endian, uint32_t first, uint32_t count, float* out) {
  float scale = in.expAdjust ? std::ldexp(1.0f, in.expAdjust) : 1.0f;
  for (uint32_t v = 0; v < count; ++v) {
    const uint8_t* p = base + size_t((first + v) * in.stride + in.offset) * 4;
    float* d = out + size_t(v) * 4;
    d[0] = d[1] = d[2] = 0; d[3] = 1;
    auto f32 = [&](int i) { uint32_t w = GpuWord(p + 4 * i, endian); float x; std::memcpy(&x, &w, 4); return x * scale; };
    switch (in.format) {
      case 6: { uint32_t w = GpuWord(p, endian); for (int c = 0; c < 4; ++c) d[c] = Component((w >> (8 * c)) & 0xFF, 8, in, scale); break; }
      case 7: { uint32_t w = GpuWord(p, endian); d[0] = Component(w & 1023, 10, in, scale); d[1] = Component((w >> 10) & 1023, 10, in, scale); d[2] = Component((w >> 20) & 1023, 10, in, scale); d[3] = Component(w >> 30, 2, in, scale); break; }
      case 16: { uint32_t w = GpuWord(p, endian); d[0] = Component(w & 2047, 11, in, scale); d[1] = Component((w >> 11) & 2047, 11, in, scale); d[2] = Component(w >> 22, 10, in, scale); break; }
      case 17: { uint32_t w = GpuWord(p, endian); d[0] = Component(w & 1023, 10, in, scale); d[1] = Component((w >> 10) & 2047, 11, in, scale); d[2] = Component(w >> 21, 11, in, scale); break; }
      case 25: { uint32_t w = GpuWord(p, endian); d[0] = Component(w & 0xFFFF, 16, in, scale); d[1] = Component(w >> 16, 16, in, scale); break; }
      case 26: { uint32_t a = GpuWord(p, endian), b = GpuWord(p + 4, endian); d[0] = Component(a & 0xFFFF, 16, in, scale); d[1] = Component(a >> 16, 16, in, scale); d[2] = Component(b & 0xFFFF, 16, in, scale); d[3] = Component(b >> 16, 16, in, scale); break; }
      case 31: { uint32_t w = GpuWord(p, endian); d[0] = Half(uint16_t(w)); d[1] = Half(uint16_t(w >> 16)); break; }
      case 32: { uint32_t a = GpuWord(p, endian), b = GpuWord(p + 4, endian); d[0] = Half(uint16_t(a)); d[1] = Half(uint16_t(a >> 16)); d[2] = Half(uint16_t(b)); d[3] = Half(uint16_t(b >> 16)); break; }
      case 33: d[0] = Component(GpuWord(p, endian), 32, in, scale); break;
      case 34: d[0] = Component(GpuWord(p, endian), 32, in, scale); d[1] = Component(GpuWord(p + 4, endian), 32, in, scale); break;
      case 35: for (int c = 0; c < 4; ++c) d[c] = Component(GpuWord(p + 4 * c, endian), 32, in, scale); break;
      case 36: d[0] = f32(0); break;
      case 37: d[0] = f32(0); d[1] = f32(1); break;
      case 38: for (int c = 0; c < 4; ++c) d[c] = f32(c); break;
      case 57: d[0] = f32(0); d[1] = f32(1); d[2] = f32(2); break;
      default: return false;
    }
  }
  return true;
}

inline uint32_t ElementBytes(uint32_t format) {
  return format == 57 ? 12 : (format == 38 || format == 35) ? 16 :
    (format == 26 || format == 32 || format == 34 || format == 37) ? 8 : 4;
}
struct Layout {
  GLenum type = GL_FLOAT;
  uint8_t components = 4, bytes = 16;
  bool normalized = false;
};
inline Layout NativeLayout(const VertexInput& in, bool half) {
  Layout l;
  // GLES2 signed-normalized mapping may differ from max(c/32767,-1).
  // Keep that case, exponent adjustment and packed 10/11-bit fields on float.
  if ((in.format == 31 || in.format == 32) && half)
    return {GL_HALF_FLOAT_OES, uint8_t(in.format == 31 ? 2 : 4), uint8_t(in.format == 31 ? 4 : 8), false};
  if (in.expAdjust) return l;
  if (in.format == 6 && (!in.isSigned || in.isInteger))
    return {in.isSigned ? GLenum(GL_BYTE) : GLenum(GL_UNSIGNED_BYTE), 4, 4, !in.isInteger};
  if ((in.format == 25 || in.format == 26) && (!in.isSigned || in.isInteger))
    return {in.isSigned ? GLenum(GL_SHORT) : GLenum(GL_UNSIGNED_SHORT), uint8_t(in.format == 25 ? 2 : 4), uint8_t(in.format == 25 ? 4 : 8), !in.isInteger};
  switch (in.format) {
    case 36: return {GL_FLOAT, 1, 4, false};
    case 37: return {GL_FLOAT, 2, 8, false};
    case 38: return {GL_FLOAT, 4, 16, false};
    case 57: return {GL_FLOAT, 3, 12, false};
    default: return l;
  }
}
struct BoneData;
struct Bounds {
  float lo[3]{}, hi[3]{};
  bool ready = false, valid = false;
};
struct Payload {
  uint64_t serial = 0, sample = 0;
  mutable std::atomic<bool> cacheable{false}; // promotion metadata; bytes stay immutable
  mutable unsigned residentKeys = 0; // recording thread only; shared aliases use one byte budget
  VertexInput input{}; // tightly packed source descriptor for reference checks
  uint32_t endian = 0, count = 0;
  Layout layout;
  std::vector<uint8_t> raw, bytes;
  mutable std::once_flag floatOnce;
  mutable std::shared_ptr<const std::vector<float>> floats;
  mutable std::shared_ptr<BoneData> boneData;  // render thread only
  mutable Bounds bounds;  // computed and read exclusively on the render thread
};
using Ref = std::shared_ptr<const Payload>;
struct BoneData {
  bool rangeReady = false;
  int minimum = 0, maximum = 0;
  std::vector<int> bones;
  std::array<uint8_t,256> slotOf{};
  Ref payload;  // remapped indices; never points back to the source
  uint64_t weightSerial = 0;
  std::vector<uint16_t> weighted;
};
struct Key {
  uint64_t address, descriptor;
  uint32_t stride, count, element;
  bool operator==(const Key&) const = default;
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    uint64_t h = k.address ^ (k.descriptor * 0x9e3779b97f4a7c15ull);
    return size_t(h ^ (uint64_t(k.stride) << 32) ^ uint64_t(k.count) * 0x100000001b3ull ^ k.element);
  }
};
// Sample complete elements at up to 16 evenly spaced vertices/indices.
// Requested fast path: no full-buffer hash or memcmp on a cache hit.
// Mutations outside these samples are not detected (UI bypasses this cache).
// Specialize the common element widths so even two-byte index samples and
// strided vertex copies use fixed-size loads/stores. Keep the same sample
// positions and hash as the generic path for uncommon layouts.
template<unsigned Width = 0>
inline uint64_t SampleWidth(const uint8_t* p, uint32_t stride, uint32_t count, uint32_t element) {
  if constexpr (Width != 0) element = Width;
  uint64_t h = 0xcbf29ce484222325ull;
  const uint32_t n = std::min(16u, count);
  for (uint32_t i = 0; i < n; ++i) {
    size_t row = count <= 16 ? i : uint64_t(i) * (count - 1) / 15;
    const uint8_t* at = p + row * stride;
    uint32_t j = 0;
    for (; j + 4 <= element; j += 4) {
      uint32_t word;
      std::memcpy(&word, at + j, 4);
      h = (h ^ word) * 0x100000001b3ull;
    }
    if (j < element) {
      uint32_t tail = 0;
      std::memcpy(&tail, at + j, element - j);
      h = (h ^ tail) * 0x100000001b3ull;
    }
  }
  return h;
}

inline uint64_t Sample(const uint8_t* p, uint32_t stride, uint32_t count, uint32_t element) {
  switch (element) {
    case 2: return SampleWidth<2>(p, stride, count, element);
    case 4: return SampleWidth<4>(p, stride, count, element);
    case 8: return SampleWidth<8>(p, stride, count, element);
    case 12: return SampleWidth<12>(p, stride, count, element);
    case 16: return SampleWidth<16>(p, stride, count, element);
    default: return SampleWidth(p, stride, count, element);
  }
}

// Um quarto das mesmas 16 posições (conferência rotativa de buffers parados).
inline uint64_t SamplePart(const uint8_t* p, uint32_t stride, uint32_t count, uint32_t element, uint32_t part) {
  uint64_t h = 0xcbf29ce484222325ull;
  const uint32_t n = std::min(16u, count);
  for (uint32_t i = part; i < n; i += 4) {
    const uint8_t* at = p + (count <= 16 ? i : uint64_t(i) * (count - 1) / 15) * stride;
    uint32_t j = 0;
    for (; j + 4 <= element; j += 4) { uint32_t w; std::memcpy(&w, at + j, 4); h = (h ^ w) * 0x100000001b3ull; }
    if (j < element) { uint32_t w = 0; std::memcpy(&w, at + j, element - j); h = (h ^ w) * 0x100000001b3ull; }
  }
  return h;
}

template<unsigned Width>
inline void CopyStrided(uint8_t* dst, const uint8_t* src, uint32_t count, uint32_t stride) {
  for (uint32_t i = 0; i < count; ++i, dst += Width, src += stride)
    std::memcpy(dst, src, Width);
}
class Cache {
  struct Entry { Ref data; std::list<Key>::iterator age; uint64_t lastFrame; unsigned stableFrames; uint64_t checked = 0, touched = 0; unsigned quiet = 0; std::array<uint64_t, 4> parts{}; };
  using Entries = std::unordered_map<Key, Entry, KeyHash>;
  Entries entries_;
  // Unordered-map nodes remain stable across rehash. The recording thread
  // invalidates a hint before erasing its node, including budget eviction.
  std::array<Entries::value_type*, 2048> recent_{};
  struct ContentHint { Key key{}; std::weak_ptr<const Payload> data; };
  std::array<ContentHint, 2048> content_{};
  static size_t RecentSlot(const Key& key) {
    uint64_t h = KeyHash{}(key);
    return ((h ^ (h >> 32)) * 0x9e3779b97f4a7c15ull) >> 53;
  }
  std::list<Key> age_;
  size_t bytes_ = 0, limit_;
  uint64_t serial_ = 0;

  void ReleaseBytes(const Payload& data) {
    if (--data.residentKeys == 0) bytes_ -= data.raw.size() + data.bytes.size();
  }

  static bool SameVertexBytes(const Key& key, const uint8_t* source, const Payload& data) {
    if (key.stride == key.element) return std::memcmp(source, data.raw.data(), data.raw.size()) == 0;
    const uint8_t* stored = data.raw.data();
    for (uint32_t i = 0; i < key.count; ++i)
      if (std::memcmp(source + size_t(i) * key.stride, stored + size_t(i) * key.element, key.element) != 0)
        return false;
    return true;
  }

 public:
  // NIER_CAPTURE_LEAN=1: a lista LRU só anda a cada 16 quadros por buffer (o splice toca 4 linhas de cache por acerto,
  // ~1.400 por quadro) e os nós do desenho são pedidos à memória antes do uso. A ordem de despejo continua LRU com folga
  // de 16 quadros; conteúdo devolvido idêntico.
  bool lean = std::getenv("NIER_CAPTURE_LEAN") && std::atoi(std::getenv("NIER_CAPTURE_LEAN"));
  void Touch(Entry& e, uint64_t frame) {
    if (lean && frame - e.touched < 16) return;
    e.touched = frame; age_.splice(age_.end(), age_, e.age);
  }
  // Pré-carga em dois passos: atalho da chave e, se ele já aponta para um nó, o nó e o começo da amostra.
  void PrefetchSlot(const Key& key) const { if (lean) __builtin_prefetch(&recent_[RecentSlot(key)]); }
  void PrefetchNode(const Key& key, const uint8_t* source) const {
    if (!lean) return;
    if (const auto* n = recent_[RecentSlot(key)]) { const auto* b = reinterpret_cast<const char*>(n); __builtin_prefetch(b); __builtin_prefetch(b + 64); __builtin_prefetch(b + 128); }
    __builtin_prefetch(source);
  }
  std::atomic<uint64_t> hits{0}, misses{0}, converted{0}, missChanged{0}, missNewKey{0}, contentReuses{0};
  explicit Cache(size_t limit = 64u << 20) : limit_(limit) {}
  size_t resident_bytes() const { return bytes_; } // recording thread only
  void Clear() {
    recent_.fill(nullptr);
    content_ = {};
    for (const auto& [key, entry] : entries_) entry.data->residentKeys = 0;
    entries_.clear();
    age_.clear();
    bytes_ = 0;
  }
  template<class Build> Ref Get(const Key& key, const uint8_t* source, uint64_t frame, Build build,
                                uint64_t revision = 0, bool reuseContent = false) {
    auto& hint = recent_[RecentSlot(key)];
    // Buffer sem mudança há 60 quadros: basta um quarto das amostras por quadro, uma vez por quadro (sombra e cena
    // usam os mesmos vértices). As 16 posições continuam cobertas a cada 4 quadros.
    static const bool fullCheck = std::getenv("NIER_FULL_CHECK") != nullptr;
    if (!revision && !fullCheck && hint && hint->first == key && hint->second.quiet >= 60) {
      auto& e = hint->second;
      const uint32_t part = uint32_t(frame) & 3;
      if (e.checked == frame || SamplePart(source, key.stride, key.count, key.element, part) == e.parts[part]) {
        if (e.checked != frame) { e.checked = frame; Touch(e, frame); }
        hits.fetch_add(1, std::memory_order_relaxed);
        return e.data;
      }
    }
    const uint64_t sample = revision ? revision : Sample(source, key.stride, key.count, key.element);
    if (!hint || !(hint->first == key)) {
      auto it = entries_.find(key);
      hint = it == entries_.end() ? nullptr : &*it;
    }
    if (hint) {
      auto& entry = hint->second;
      const auto& old = entry.data;
      if (old->sample == sample) {
        if (entry.stableFrames < 2 && entry.lastFrame != frame) {
          entry.lastFrame = frame;
          if (++entry.stableFrames == 2) old->cacheable.store(true, std::memory_order_relaxed);
        }
        if (entry.checked != frame) {
          entry.checked = frame;
          if (!revision && entry.quiet < 60 && ++entry.quiet == 60)
            for (uint32_t k = 0; k < 4; ++k) entry.parts[k] = SamplePart(source, key.stride, key.count, key.element, k);
        }
        Touch(entry, frame);
        hits.fetch_add(1, std::memory_order_relaxed);
        return old;
      }
      ReleaseBytes(*old);
      age_.erase(entry.age);
      hint = nullptr;
      entries_.erase(key);
      ++missChanged;
    } else ++missNewKey;
    const Key contentKey{sample, key.descriptor, 0, key.count, key.element};
    auto* content = reuseContent ? &content_[RecentSlot(contentKey)] : nullptr;
    Ref data;
    if (content && content->key == contentKey) {
      auto candidate = content->data.lock();
      if (candidate && SameVertexBytes(key, source, *candidate)) {
        data = std::move(candidate);
        data->cacheable.store(true, std::memory_order_relaxed);
        contentReuses.fetch_add(1, std::memory_order_relaxed);
      }
    }
    if (!data) {
      auto fresh = std::make_shared<Payload>();
      fresh->serial = ++serial_; fresh->sample = sample;
      fresh->raw.resize(size_t(key.count) * key.element);
      if (key.stride == key.element) std::memcpy(fresh->raw.data(), source, fresh->raw.size());
      else switch (key.element) {
        case 4: CopyStrided<4>(fresh->raw.data(), source, key.count, key.stride); break;
        case 8: CopyStrided<8>(fresh->raw.data(), source, key.count, key.stride); break;
        case 12: CopyStrided<12>(fresh->raw.data(), source, key.count, key.stride); break;
        case 16: CopyStrided<16>(fresh->raw.data(), source, key.count, key.stride); break;
        default:
          for (uint32_t i = 0; i < key.count; ++i)
            std::memcpy(fresh->raw.data() + size_t(i) * key.element, source + size_t(i) * key.stride, key.element);
      }
      if (!build(*fresh)) return {};
      converted += fresh->bytes.size();
      data = std::move(fresh);
      if (content) *content = {contentKey, data};
    }
    ++misses;
    size_t cost = data->raw.size() + data->bytes.size();
    while (!age_.empty() && (bytes_ + (data->residentKeys ? 0 : cost) > limit_ || entries_.size() >= 4096)) {
      auto victim = entries_.find(age_.front());
      ReleaseBytes(*victim->second.data);
      auto& victimHint = recent_[RecentSlot(victim->first)];
      if (victimHint == &*victim) victimHint = nullptr;
      entries_.erase(victim); age_.pop_front();
    }
    if (cost <= limit_) {
      age_.push_back(key);
      hint = &*entries_.emplace(key, Entry{data, std::prev(age_.end()), frame, 1, 0, frame}).first;
      if (data->residentKeys++ == 0) bytes_ += cost;
    }
    return data; // outstanding frames keep evicted snapshots alive
  }
  static Key VertexKey(const VertexInput& in, const uint8_t* base, uint32_t endian, uint32_t count, bool half) {
    const uint64_t descriptor = in.format | (uint64_t(endian) << 8) | (uint64_t(in.isSigned) << 10) |
      (uint64_t(in.isInteger) << 11) | (uint64_t(half) << 12) | (uint64_t(uint32_t(in.expAdjust)) << 32);
    return {uintptr_t(base + size_t(in.offset) * 4), descriptor, in.stride * 4, count, ElementBytes(in.format)};
  }
  Ref Vertex(const VertexInput& in, const uint8_t* base, uint32_t endian, uint32_t count, bool half, uint64_t frame = 0) {
    static const bool reuseContent = [] {
      const char* value = std::getenv("NIER_VERTEX_CONTENT_CACHE");
      return !value || std::strcmp(value, "0") != 0;
    }();
    const Key key = VertexKey(in, base, endian, count, half);
    const uint32_t element = key.element;
    const uint8_t* source = base + size_t(in.offset) * 4;
    return Get(key, source, frame, [&](Payload& p) {
      p.input = in; p.input.stride = element / 4; p.input.offset = 0;
      p.endian = endian; p.count = count; p.layout = NativeLayout(in, half);
      p.bytes.resize(size_t(count) * p.layout.bytes);
      const bool native = p.layout.type != GL_FLOAT ||
        (!in.expAdjust && (in.format == 36 || in.format == 37 || in.format == 38 || in.format == 57));
      if (native) {
        for (size_t i = 0; i < p.bytes.size(); i += 4) {
          uint32_t word = GpuWord(p.raw.data() + i, endian);
          std::memcpy(p.bytes.data() + i, &word, 4);
        }
        return true;
      }
      return ConvertInput(p.input, p.raw.data(), endian, 0, count, reinterpret_cast<float*>(p.bytes.data()));
    }, 0, reuseContent);
  }
  Ref Indices(uint64_t address, const uint16_t* src, uint32_t count, uint64_t frame = 0, uint64_t revision = 0) {
    // A nonzero revision belongs to a byte-for-byte validated triangulation.
    // A different namespace keeps sampled and validated entries distinct.
    return Get({address, revision ? ~1ull : ~0ull, 2, count, 2}, reinterpret_cast<const uint8_t*>(src), frame, [&](Payload& p) {
      p.bytes = p.raw; p.count = count; p.layout = {GL_UNSIGNED_SHORT, 1, 2, false}; return true;
    }, revision);
  }
};
} // namespace nier::render::buffers
