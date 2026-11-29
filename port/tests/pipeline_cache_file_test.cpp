#include "../render/vk/pipeline_cache_file.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <filesystem>
#include <fstream>

// Pass a scratch directory on the test disk.
int main(int argc, char **argv) {
    if (argc != 2)
        return 2;
    std::string pattern = (std::filesystem::path(argv[1]) / "nier-pipeline-XXXXXX").string();
    if (!mkdtemp(pattern.data()))
        return 2;
    const std::filesystem::path dir(pattern), path = dir / "pipelines.bin";
    const std::vector<uint8_t> initial(64, 7), latest(65536, 83);
    {
        std::ofstream f(path, std::ios::binary);
        f.write(reinterpret_cast<const char *>(initial.data()), initial.size());
    }
    const auto stamp = std::filesystem::last_write_time(path);
    {
        nxgl::PipelineCacheFile writer;
        writer.start(path.string(), initial);
        writer.submit(initial);
    }
    assert(std::filesystem::last_write_time(path) == stamp);
    {
        nxgl::PipelineCacheFile writer;
        writer.start(path.string(), initial);
        for (uint8_t i = 0; i < 100; ++i)
            writer.submit(std::vector<uint8_t>(16384, i));
        writer.submit(latest);
    }
    std::ifstream input(path, std::ios::binary);
    const std::vector<uint8_t> actual(std::istreambuf_iterator<char>(input), {});
    assert(actual == latest);
    assert(std::distance(std::filesystem::directory_iterator(dir), {}) == 1);
    // A failed rename must preserve the existing destination and remove its
    // temporary file. A directory makes this check independent of privileges.
    const auto blocked = dir / "blocked";
    std::filesystem::create_directory(blocked);
    {
        nxgl::PipelineCacheFile writer;
        writer.start(blocked.string(), {});
        writer.submit(latest);
    }
    assert(std::filesystem::is_directory(blocked));
    assert(std::distance(std::filesystem::directory_iterator(dir), {}) == 2);
    std::filesystem::remove(blocked);
    input.close();
    std::filesystem::remove(path);
    std::filesystem::remove(dir);
}
