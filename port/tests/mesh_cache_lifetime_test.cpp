// Exercise the actual render/skin conversion and its ownership across eviction.
#include "../render/renderer.cpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <barrier>

int main() {
    using namespace nier::render;
    constexpr unsigned count = 128;
    buffers::Cache cache(64 * 1024);
    VertexInput in{};
    in.format = 57;
    in.stride = 3;
    std::vector<uint32_t> words(count * 3);
    for (unsigned i = 0; i < words.size(); ++i)
        words[i] = __builtin_bswap32(std::bit_cast<uint32_t>(float(i) - 50.f));
    auto data = cache.Vertex(in, reinterpret_cast<const uint8_t *>(words.data()), 2, count, false);
    assert(data);
    // The console's 8-in-32 order is represented by endian 2.
    std::barrier start(3);
    std::shared_ptr<const std::vector<float>> a, b;
    const auto misses = g_convMisses.load();
    std::thread first([&] {
        start.arrive_and_wait();
        a = FloatsFor(data, count);
    });
    std::thread second([&] {
        start.arrive_and_wait();
        b = FloatsFor(data, count);
    });
    start.arrive_and_wait();
    first.join();
    second.join();
    assert(a && a == b && g_convMisses.load() == misses + 1);
    assert(a->front() == -50.f && (*a)[4] == -47.f);
    const auto &bounds = BoundsFor(data);
    assert(bounds.valid && bounds.lo[0] == -50.f && bounds.hi[0] == 331.f);
    std::weak_ptr<const std::vector<float>> retired = a;
    a.reset();
    b.reset();
    data.reset();
    for (unsigned frame = 0; frame < 128; ++frame) {
        words[0] = __builtin_bswap32(std::bit_cast<uint32_t>(float(frame)));
        auto next = cache.Vertex(in, reinterpret_cast<const uint8_t *>(words.data()), 2, count, false, frame);
        assert(FloatsFor(next, count) && BoundsFor(next).valid);
    }
    assert(retired.expired());

    VertexInput bones{};
    bones.format = 6;
    bones.stride = 1;
    bones.isInteger = true;
    std::vector<uint8_t> indices(count * 4, 3);
    auto indexData = cache.Vertex(bones, indices.data(), 0, count, false);
    const auto *remap = BoneRemapFor(indexData, count);
    assert(remap && remap->bones.size() == 1 && remap->bones[0] == 3);
    std::weak_ptr<const buffers::Payload> remapped = remap->payload;
    indexData.reset();
    cache.Clear();
    assert(remapped.expired());
}
