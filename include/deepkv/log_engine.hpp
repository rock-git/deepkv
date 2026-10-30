#pragma once

#include "deepkv/block_device.hpp"
#include "deepkv/superblock.hpp"

#include <stdexcept>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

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
// device) and replays. A checkpoint in the superblock slot skips sealed
// segments; the open tail is always replayed, so a torn tail is still dropped.
// Segment GC, when enabled, rewrites cold sealed segments on this thread.
//
// The engine does not own `device`. The device must outlive the engine.
class LogEngine {
 public:
    struct Options {
        // Used only when formatting a blank device. Ignored if a superblock exists.
        uint64_t segment_size = kDefaultSegmentSize;
        // GC a sealed segment when live bytes * 100 < used bytes * this percent.
        // 0 disables GC. 100 reclaims a segment that has any dead bytes.
        unsigned gc_live_percent = 0;
        // Recently read values kept in memory. 0 disables the cache.
        unsigned value_cache_entries = 0;
    };

    explicit LogEngine(BlockDevice& device, Options options);
    explicit LogEngine(BlockDevice& device) : LogEngine(device, Options{}) {}
    ~LogEngine();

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

    // Live keys with this prefix, sorted. An empty prefix visits every live key.
    // This is not a disk-ordered range scan.
    [[nodiscard]] std::vector<std::string> scan(std::string_view prefix) const;

    // Durability across crash. Not required for Get to observe Put.
    void flush();

 private:
    // 40-bit byte offset and 24-bit record length. The old layout was a uint64
    // plus a uint32 and padded to 16 bytes.
    struct IndexEntry {
        static constexpr uint64_t kOffsetBits = 40;
        static constexpr uint64_t kOffsetMask = (uint64_t{1} << kOffsetBits) - 1;
        static constexpr uint32_t kLengthBits = 24;

        uint64_t packed = 0;

        [[nodiscard]] static IndexEntry make(uint64_t offset, uint32_t length) {
            if (offset > kOffsetMask || length >= (uint32_t{1} << kLengthBits)) {
                throw std::runtime_error("deepkv: index entry does not pack");
            }
            IndexEntry entry;
            entry.packed = offset | (uint64_t{length} << kOffsetBits);
            return entry;
        }

        [[nodiscard]] uint64_t offset() const { return packed & kOffsetMask; }
        [[nodiscard]] uint32_t length() const { return static_cast<uint32_t>(packed >> kOffsetBits); }
    };
    static_assert(sizeof(IndexEntry) == sizeof(uint64_t));

    struct Hasher {
        using is_transparent = void;
        std::size_t operator()(std::string_view text) const noexcept {
            return std::hash<std::string_view>{}(text);
        }
    };

    struct SegmentMeta {
        uint64_t sequence = 0;
        uint64_t used_bytes = 0;
        uint64_t live_bytes = 0;
        bool present = false;
        bool sealed = false;
    };

    struct Tail {
        uint64_t pos = 0;
        bool torn = false;
        bool clean = false;
        bool packed = false;
    };

    bool load_superblock();
    void format(const Options& options);
    void replay();
    bool try_load_checkpoint();
    void replay_sorted(bool skip_checkpointed);
    Tail replay_segment_records(uint64_t slot, bool apply);
    void remember(std::string key, uint64_t offset, uint32_t length);
    void forget(std::string_view key);
    void append(std::string_view key, std::string_view value, uint32_t flags);
    void ensure_room(std::size_t needed);
    void open_segment(uint64_t segment_id);
    void maybe_gc();
    void release_segment(uint64_t slot);
    void write_checkpoint();
    [[nodiscard]] std::optional<std::string> cache_find(std::string_view key) const;
    void cache_store(std::string_view key, std::string_view value) const;
    void cache_drop(std::string_view key) const;
    [[nodiscard]] uint64_t segment_count() const;
    [[nodiscard]] uint64_t segment_base(uint64_t segment_id) const;
    [[nodiscard]] uint64_t slot_of(uint64_t offset) const;
    [[nodiscard]] bool is_zero_range(uint64_t begin, uint64_t end) const;
    void zero_range(uint64_t begin, uint64_t end);
    [[nodiscard]] std::optional<uint64_t> lowest_free_slot() const;

    BlockDevice& device_;
    Superblock superblock_{};
    unsigned superblock_slot_ = 0;
    unsigned gc_live_percent_ = 0;
    unsigned value_cache_entries_ = 0;
    mutable std::vector<std::pair<std::string, std::string>> value_cache_;
    bool gc_running_ = false;
    uint64_t next_sequence_ = 1;
    uint64_t active_segment_ = 0;
    uint64_t append_offset_ = 0;
    bool have_append_point_ = false;
    std::vector<SegmentMeta> meta_;
    std::unordered_map<std::string, IndexEntry, Hasher, std::equal_to<>> index_;
};

}  // namespace deepkv
