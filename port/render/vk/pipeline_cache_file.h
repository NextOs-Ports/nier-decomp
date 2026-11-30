#pragma once

#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <unistd.h>

namespace nxgl {

// Disk I/O stays off the presentation thread. A newer driver snapshot
// supersedes any snapshot still waiting to be written.
class PipelineCacheFile {
    std::string path_;
    std::vector<uint8_t> previous_, pending_;
    std::function<std::vector<uint8_t>()> producer_;
    std::mutex mutex_;
    std::condition_variable ready_;
    bool stopping_ = false;
    std::thread thread_;

    bool replace(const std::vector<uint8_t> &bytes) const {
        std::string temp = path_ + ".XXXXXX";
        const int fd = mkstemp(temp.data());
        if (fd < 0)
            return false;
        FILE *file = fdopen(fd, "wb");
        if (!file) {
            close(fd);
            std::remove(temp.c_str());
            return false;
        }
        const bool complete = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        const bool closed = std::fclose(file) == 0;
        if (complete && closed && std::rename(temp.c_str(), path_.c_str()) == 0)
            return true;
        std::remove(temp.c_str());
        return false;
    }

    void run() {
        for (;;) {
            std::vector<uint8_t> bytes;
            std::function<std::vector<uint8_t>()> producer;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [&] { return stopping_ || !pending_.empty() || producer_; });
                if (!pending_.empty())
                    bytes.swap(pending_);
                else if (stopping_)
                    return;  // nada de chamar o driver durante o encerramento
                else
                    producer.swap(producer_);
            }
            if (producer)
                bytes = producer();
            if (bytes.empty())
                continue;
            if (bytes != previous_ && replace(bytes))
                previous_ = std::move(bytes);
        }
    }

  public:
    void start(std::string path, std::vector<uint8_t> initial) {
        if (path.empty() || thread_.joinable())
            return;
        path_ = std::move(path);
        previous_ = std::move(initial);
        try {
            thread_ = std::thread([this] { run(); });
        } catch (const std::system_error &e) {
            std::fprintf(stderr, "[nxgl] cache de pipelines: %s\n", e.what());
        }
    }
    void submit(std::vector<uint8_t> bytes) {
        if (bytes.empty() || !thread_.joinable())
            return;
        {
            std::lock_guard lock(mutex_);
            pending_.swap(bytes);
        }
        ready_.notify_one();
    }
    // O conteúdo é pedido ao driver nesta thread, fora da thread de desenho.
    void request(std::function<std::vector<uint8_t>()> producer) {
        if (!thread_.joinable())
            return;
        {
            std::lock_guard lock(mutex_);
            producer_ = std::move(producer);
        }
        ready_.notify_one();
    }
    ~PipelineCacheFile() {
        if (!thread_.joinable())
            return;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        thread_.join();
    }
};
} // namespace nxgl
