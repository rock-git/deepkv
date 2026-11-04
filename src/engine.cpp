#include "deepkv/engine.hpp"

#include "deepkv/file_io_queue.hpp"

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace deepkv {
namespace {

// Byte window over a shared device. Each reactor's log starts at offset 0 of its window.
class SliceDevice final : public BlockDevice {
 public:
    SliceDevice(BlockDevice& parent, uint64_t base, uint64_t length) : parent_(parent), base_(base), length_(length) {}

    void read(uint64_t offset, void* buf, size_t length) const override {
        ensure_open();
        check(offset, length);
        parent_.read(base_ + offset, buf, length);
    }

    void write(uint64_t offset, const void* buf, size_t length) override {
        ensure_open();
        check(offset, length);
        parent_.write(base_ + offset, buf, length);
    }

    void sync() override {
        ensure_open();
        parent_.sync();
    }

    uint64_t size() const override {
        ensure_open();
        return length_;
    }

    void close() noexcept override { open_ = false; }

 private:
    void ensure_open() const {
        if (!open_) {
            throw std::runtime_error("deepkv: device is closed");
        }
    }

    void check(uint64_t offset, size_t length) const {
        if (length == 0) {
            return;
        }
        if (offset > length_ || length > length_ - offset) {
            throw std::out_of_range("deepkv: I/O past end of reactor shard");
        }
    }

    BlockDevice& parent_;
    uint64_t base_ = 0;
    uint64_t length_ = 0;
    bool open_ = true;
};

// BlockDevice LogEngine already speaks, implemented as submit + poll on an IoQueue.
class IoDevice final : public BlockDevice {
 public:
    IoDevice(IoQueue& queue, BlockDevice& backing) : queue_(queue), backing_(backing) {}

    void read(uint64_t offset, void* buf, size_t length) const override {
        if (length == 0) {
            return;
        }
        wait(queue_.submit_read(offset, buf, length));
    }

    void write(uint64_t offset, const void* buf, size_t length) override {
        if (length == 0) {
            return;
        }
        wait(queue_.submit_write(offset, buf, length));
    }

    void sync() override { queue_.sync(); }
    uint64_t size() const override { return backing_.size(); }
    void close() noexcept override { backing_.close(); }

 private:
    void wait(uint64_t id) const {
        for (;;) {
            const std::optional<IoCompletion> done = queue_.poll();
            if (!done) {
                std::this_thread::yield();
                continue;
            }
            if (done->id != id) {
                throw std::runtime_error("deepkv: unexpected I/O completion");
            }
            if (done->status != 0) {
                throw std::system_error(done->status, std::generic_category(), "deepkv: I/O completion");
            }
            return;
        }
    }

    IoQueue& queue_;
    BlockDevice& backing_;
};

uint64_t fnv1a(std::string_view key) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char byte : key) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

struct Shard {
    std::unique_ptr<SliceDevice> slice;
    std::unique_ptr<IoQueue> queue;
    std::unique_ptr<IoDevice> io;
    std::unique_ptr<LogEngine> engine;
    std::mutex mu;
    std::condition_variable cv;
    std::queue<std::function<void()>> tasks;
    bool stop = false;
    std::thread thread;

    ~Shard() { shutdown(); }

    void start() { thread = std::thread([this] { loop(); }); }

    void shutdown() {
        {
            std::lock_guard lock(mu);
            stop = true;
        }
        cv.notify_one();
        if (thread.joinable()) {
            thread.join();
        }
    }

    void loop() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mu);
                cv.wait(lock, [&] { return stop || !tasks.empty(); });
                if (tasks.empty()) {
                    return;
                }
                task = std::move(tasks.front());
                tasks.pop();
            }
            task();
        }
    }
};

template <class F>
auto dispatch(Shard& shard, F&& fn) -> decltype(fn()) {
    using Result = decltype(fn());
    std::promise<Result> promise;
    auto future = promise.get_future();
    {
        std::lock_guard lock(shard.mu);
        if (shard.stop) {
            throw std::runtime_error("deepkv: engine is stopped");
        }
        shard.tasks.push([&] {
            try {
                if constexpr (std::is_void_v<Result>) {
                    fn();
                    promise.set_value();
                } else {
                    promise.set_value(fn());
                }
            } catch (...) {
                promise.set_exception(std::current_exception());
            }
        });
    }
    shard.cv.notify_one();
    return future.get();
}

}  // namespace

struct Engine::Impl {
    std::vector<std::unique_ptr<Shard>> shards;

    Impl(BlockDevice& device, Engine::Options options) {
        if (options.reactors == 0) {
            throw std::invalid_argument("deepkv: reactors must be > 0");
        }
        if (device.size() / options.reactors == 0) {
            throw std::invalid_argument("deepkv: device is smaller than the reactor count");
        }
        const uint64_t align = std::max<uint64_t>(1, device.io_alignment());
        const uint64_t span_raw = device.size() / options.reactors;
        const uint64_t span = (span_raw / align) * align;
        if (span == 0) {
            throw std::invalid_argument("deepkv: device is smaller than the reactor count");
        }
        auto* queues = dynamic_cast<IoQueueProvider*>(&device);
        shards.reserve(options.reactors);
        for (unsigned i = 0; i < options.reactors; ++i) {
            const uint64_t base = span * i;
            const uint64_t length = (i + 1 == options.reactors) ? device.size() - base : span;
            auto shard = std::make_unique<Shard>();
            shard->slice = std::make_unique<SliceDevice>(device, base, length);
            if (queues != nullptr) {
                shard->queue = queues->open_queue(base, length);
            } else {
                shard->queue = std::make_unique<FileIoQueue>(*shard->slice);
            }
            shard->io = std::make_unique<IoDevice>(*shard->queue, *shard->slice);
            LogEngine::Options log_options;
            log_options.segment_size = options.segment_size;
            log_options.gc_live_percent = options.gc_live_percent;
            log_options.value_cache_entries = options.value_cache_entries;
            shard->engine = std::make_unique<LogEngine>(*shard->io, log_options);
            shards.push_back(std::move(shard));
        }
        for (const auto& shard : shards) {
            shard->start();
        }
    }

    ~Impl() {
        for (auto& shard : shards) {
            shard->shutdown();
        }
    }

    std::size_t shard_for(std::string_view key) const { return static_cast<std::size_t>(fnv1a(key) % shards.size()); }
};

Engine::Engine(BlockDevice& device, Options options) : impl_(std::make_unique<Impl>(device, options)) {}

Engine::~Engine() = default;

void Engine::put(std::string_view key, std::string_view value) {
    Shard& shard = *impl_->shards[impl_->shard_for(key)];
    dispatch(shard, [&] { shard.engine->put(key, value); });
}

std::optional<std::string> Engine::get(std::string_view key) const {
    Shard& shard = *impl_->shards[impl_->shard_for(key)];
    return dispatch(shard, [&] { return shard.engine->get(key); });
}

bool Engine::erase(std::string_view key) {
    Shard& shard = *impl_->shards[impl_->shard_for(key)];
    return dispatch(shard, [&] { return shard.engine->erase(key); });
}

void Engine::flush() {
    for (auto& shard : impl_->shards) {
        dispatch(*shard, [&] { shard->engine->flush(); });
    }
}

std::vector<std::string> Engine::scan(std::string_view prefix) const {
    std::vector<std::string> keys;
    for (auto& shard : impl_->shards) {
        auto part = dispatch(*shard, [&] { return shard->engine->scan(prefix); });
        keys.insert(keys.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

}  // namespace deepkv
