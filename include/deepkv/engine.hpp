#pragma once

#include "deepkv/block_device.hpp"
#include "deepkv/log_engine.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace deepkv {

// Sharded engine. Callers use Put / Get / erase and do not pick a reactor.
//
// The key is hashed onto a reactor. Each reactor is one thread, one IoQueue,
// and one LogEngine over a fixed byte window of `device` (its own superblock
// and segments). Ops for one key stay on that thread. Different keys on
// different reactors run concurrently. reactors == 1 keeps the Phase 1 layout:
// a single log over the whole device. Reopen with the same reactor count.
//
// The engine does not own `device`. The device must outlive the engine.
class Engine {
 public:
    struct Options {
        // Used only when a shard is blank. Ignored when that shard already has a superblock.
        uint64_t segment_size = kDefaultSegmentSize;
        // Key-hash shards. Must match the count used when the device was first opened.
        unsigned reactors = 1;
        // 0 keeps GC off. Otherwise the same threshold as LogEngine::Options.
        unsigned gc_live_percent = 0;
    };

    explicit Engine(BlockDevice& device, Options options);
    explicit Engine(BlockDevice& device) : Engine(device, Options{}) {}
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void put(std::string_view key, std::string_view value);

    [[nodiscard]] std::optional<std::string> get(std::string_view key) const;

    // Delete. `delete` is a C++ keyword, so the operation is erase; del is the same call.
    [[nodiscard]] bool erase(std::string_view key);
    [[nodiscard]] bool del(std::string_view key) { return erase(key); }

    // Durability across crash. Not required for Get to observe Put.
    void flush();

 private:
    struct Impl;
    mutable std::unique_ptr<Impl> impl_;
};

}  // namespace deepkv
