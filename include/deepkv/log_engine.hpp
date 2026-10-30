#pragma once

#include "deepkv/block_device.hpp"
#include "deepkv/superblock.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace deepkv {

inline constexpr uint64_t kDefaultSegmentSize = 2ull << 20;

// Single-threaded Bitcask-style log. One reactor thread owns one LogEngine.
// The public Engine shards keys across these logs.
//
// The device starts with a dual-slot superblock and then fixed-size segments.
// Put and Erase append a CRC'd record inside the active segment and update an
// in-memory map of key -> {offset, length}. Get reads that record back.
//
// The constructor loads the newest valid superblock (or formats a blank
// device) and replays every segment. A torn tail — a bad record with only
// zeros after it — is discarded so the next Put overwrites it. A bad record
// with committed data after it fails open. There is no GC or locking.
//
// The engine does not own `device`. The device must outlive the engine.
class LogEngine {
 public:
    struct Options {
        // Used only when formatting a blank device. Ignored if a superblock exists.
        uint64_t segment_size = kDefaultSegmentSize;
    };

    explicit LogEngine(BlockDevice& device, Options options);
    explicit LogEngine(BlockDevice& device) : LogEngine(device, Options{}) {}

    LogEngine(const LogEngine&) = delete;
    LogEngine& operator=(const LogEngine&) = delete;

    // Append `value`. A later Put for the same key wins. Empty keys and values
    // larger than 1 MiB throw std::invalid_argument. A full device throws
    // std::runtime_error. Visibility does not require flush().
    void put(std::string_view key, std::string_view value);

    // Latest value, or nullopt if the key was never stored or was erased.
    // Throws std::runtime_error if the record on the device fails its CRC.
    [[nodiscard]] std::optional<std::string> get(std::string_view key) const;

    // Delete. Appends a tombstone and drops the key from the index. Returns false
    // and writes nothing when `key` is absent. `delete` is a C++ keyword, so the
    // operation is `erase`; `del` is the same function.
    [[nodiscard]] bool erase(std::string_view key);
    [[nodiscard]] bool del(std::string_view key) { return erase(key); }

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

    void recover(const Options& options);
    void format(const Options& options);
    void replay();
    void append(std::string_view key, std::string_view value, uint32_t flags);
    void ensure_room(std::size_t needed);
    void open_segment(uint64_t segment_id);
    [[nodiscard]] uint64_t segment_count() const;
    [[nodiscard]] uint64_t segment_base(uint64_t segment_id) const;
    [[nodiscard]] bool next_segment_committed(uint64_t segment_id) const;
    [[nodiscard]] bool is_zero_range(uint64_t begin, uint64_t end) const;
    void zero_range(uint64_t begin, uint64_t end);

    BlockDevice& device_;
    Superblock superblock_{};
    uint64_t active_segment_ = 0;
    uint64_t append_offset_ = 0;
    bool have_append_point_ = false;
    std::unordered_map<std::string, IndexEntry, Hasher, std::equal_to<>> index_;
};

}  // namespace deepkv
