#pragma once

#include "deepkv/block_device.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace deepkv {

// Single-threaded Bitcask-style engine.
//
// Put and Erase append a CRC'd record and update an in-memory map of
// key -> {offset, length}. Get reads that record back. The constructor
// replays the log from the start of the device and rebuilds the map.
// There is no GC, compaction, or locking.
//
// The engine does not own `device`. The device must outlive the engine.
class Engine {
 public:
    explicit Engine(BlockDevice& device);

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Append `value`. A later Put for the same key wins. Empty keys and values
    // larger than 1 MiB throw std::invalid_argument. A full device throws
    // std::runtime_error. Visibility does not require flush().
    void put(std::string_view key, std::string_view value);

    // Latest value, or nullopt if the key was never stored or was erased.
    // Throws std::runtime_error if the record on the device fails its CRC.
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const;

    // Append a tombstone. Returns false and writes nothing when `key` is absent.
    [[nodiscard]] bool erase(std::string_view key);

    // Durability across crash. Not required for Get to observe Put.
    void flush();

 private:
    struct IndexEntry {
        uint64_t offset = 0;
        uint32_t length = 0;
    };

    struct Hasher {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept {
            return std::hash<std::string_view>{}(text);
        }
    };

    void replay();
    void append(std::string_view key, std::string_view value, uint32_t flags);

    BlockDevice& device_;
    uint64_t tail_ = 0;
    std::unordered_map<std::string, IndexEntry, Hasher, std::equal_to<>> index_;
};

}  // namespace deepkv
