#include "deepkv/log_engine.hpp"

#include "deepkv/crc32.hpp"
#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"
#include "le.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace deepkv {
namespace {

constexpr uint64_t kMinSegmentSize = kSegmentHeaderBytes + kRecordHeaderBytes + 1;
constexpr uint32_t kCheckpointMagic = 0x43564B44u;  // 'D','K','V','C'
constexpr std::size_t kCheckpointHeader = 24;

[[noreturn]] void corrupt(const std::string& why) {
    throw std::runtime_error("deepkv: " + why);
}

void check_key(std::string_view key) {
    if (key.empty() || key.size() > kMaxKeySize) {
        throw std::invalid_argument("deepkv: key must be 1..65536 bytes");
    }
}

struct FoundSegment {
    uint64_t slot = 0;
    uint64_t sequence = 0;
};

}  // namespace

LogEngine::LogEngine(BlockDevice& device, Options options) : device_(device) {
    if (options.gc_live_percent > 100) {
        throw std::invalid_argument("deepkv: gc_live_percent must be 0..100");
    }
    gc_live_percent_ = options.gc_live_percent;
    value_cache_entries_ = options.value_cache_entries;
    if (!load_superblock()) {
        format(options);
    }
    replay();
}

LogEngine::~LogEngine() {
    try {
        write_checkpoint();
    } catch (...) {
    }
}

void LogEngine::put(std::string_view key, std::string_view value) {
    check_key(key);
    if (value.size() > kMaxValueSize) {
        throw std::invalid_argument("deepkv: value exceeds 1 MiB");
    }
    append(key, value, 0);
    cache_store(key, value);
    maybe_gc();
}

std::optional<std::string> LogEngine::get(std::string_view key) const {
    check_key(key);
    const auto it = index_.find(key);
    if (it == index_.end()) {
        return std::nullopt;
    }
    if (const auto hit = cache_find(key)) {
        return hit;
    }
    std::vector<std::byte> buf(it->second.length());
    device_.read(it->second.offset(), buf.data(), buf.size());
    Record record;
    size_t consumed = 0;
    if (decode_record(buf, record, consumed) != DecodeStatus::kOk || consumed != buf.size()) {
        corrupt("crc mismatch while reading");
    }
    cache_store(key, record.value);
    return std::move(record.value);
}

bool LogEngine::erase(std::string_view key) {
    check_key(key);
    if (index_.find(key) == index_.end()) {
        return false;
    }
    append(key, {}, kFlagTombstone);
    maybe_gc();
    return true;
}

void LogEngine::flush() {
    write_checkpoint();
    device_.sync();
}

bool LogEngine::load_superblock() {
    std::optional<Superblock> best;
    unsigned best_slot = 0;
    bool invalid = false;
    if (device_.size() < kDataOffset) {
        corrupt("device is smaller than the superblock");
    }
    for (unsigned slot = 0; slot < kSuperblockSlots; ++slot) {
        const SlotRead read = read_superblock_slot(device_, slot);
        if (read.state == SlotState::kInvalid) {
            invalid = true;
            continue;
        }
        if (read.state == SlotState::kValid &&
            (!best || read.superblock.generation >= best->generation)) {
            best = read.superblock;
            best_slot = slot;
        }
    }
    if (best) {
        superblock_ = *best;
        superblock_slot_ = best_slot;
        if (superblock_.data_offset != kDataOffset || superblock_.segment_size < kMinSegmentSize) {
            corrupt("unsupported superblock geometry");
        }
        return true;
    }
    if (invalid) {
        corrupt("superblock is corrupt");
    }
    return false;
}

void LogEngine::format(const Options& options) {
    if (options.segment_size < kMinSegmentSize) {
        throw std::invalid_argument("deepkv: segment_size is too small");
    }
    if (device_.size() < kDataOffset || options.segment_size > device_.size() - kDataOffset) {
        throw std::runtime_error("deepkv: device cannot hold the superblock plus one segment");
    }
    superblock_ = {};
    superblock_.version = kSuperblockVersion;
    superblock_.segment_size = options.segment_size;
    superblock_.data_offset = kDataOffset;
    superblock_.generation = 1;
    superblock_.segments_opened = 0;
    superblock_.checkpoint_sequence = 0;
    write_superblock_slot(device_, 0, superblock_);
    write_superblock_slot(device_, 1, superblock_);
    superblock_slot_ = 1;
}

void LogEngine::replay() {
    index_.clear();
    have_append_point_ = false;
    active_segment_ = 0;
    append_offset_ = 0;
    next_sequence_ = 1;
    meta_.assign(static_cast<std::size_t>(segment_count()), SegmentMeta{});
    if (!try_load_checkpoint()) {
        replay_sorted(false);
        return;
    }
    replay_sorted(true);
}

bool LogEngine::try_load_checkpoint() {
    if (superblock_.checkpoint_sequence == 0) {
        return false;
    }
    const uint64_t blob_off =
        static_cast<uint64_t>(superblock_slot_) * kSuperblockSlotBytes + kSuperblockBytes;
    const std::size_t blob_cap = static_cast<std::size_t>(kSuperblockSlotBytes - kSuperblockBytes);
    std::vector<std::byte> raw(blob_cap);
    device_.read(blob_off, raw.data(), raw.size());
    if (raw.size() < kCheckpointHeader || load_u32(raw.data()) != kCheckpointMagic) {
        return false;
    }
    const uint32_t stored = load_u32(raw.data() + 4);
    const uint32_t count = load_u32(raw.data() + 8);
    const uint64_t covered = load_u64(raw.data() + 16);
    if (covered != superblock_.checkpoint_sequence) {
        return false;
    }
    std::size_t cursor = kCheckpointHeader;
    std::vector<std::pair<std::string, IndexEntry>> entries;
    entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (cursor + 16 > raw.size()) {
            return false;
        }
        const uint32_t key_len = load_u32(raw.data() + cursor);
        const uint32_t rec_len = load_u32(raw.data() + cursor + 4);
        const uint64_t offset = load_u64(raw.data() + cursor + 8);
        cursor += 16;
        if (key_len == 0 || key_len > kMaxKeySize || cursor + key_len > raw.size()) {
            return false;
        }
        std::string key(key_len, '\0');
        std::memcpy(key.data(), raw.data() + cursor, key_len);
        cursor += key_len;
        entries.push_back({std::move(key), IndexEntry::make(offset, rec_len)});
    }
    const uint32_t actual = crc32(std::span<const std::byte>(raw.data() + 8, cursor - 8));
    if (actual != stored) {
        return false;
    }
    for (auto& entry : entries) {
        const uint64_t slot = slot_of(entry.second.offset());
        if (slot >= meta_.size()) {
            index_.clear();
            for (auto& meta : meta_) {
                meta.live_bytes = 0;
                meta.used_bytes = 0;
            }
            return false;
        }
        index_.insert_or_assign(std::move(entry.first), entry.second);
        meta_[static_cast<std::size_t>(slot)].live_bytes += entry.second.length();
        meta_[static_cast<std::size_t>(slot)].used_bytes += entry.second.length();
    }
    return true;
}

void LogEngine::replay_sorted(bool skip_checkpointed) {
    std::vector<FoundSegment> found;
    const uint64_t slots = segment_count();
    found.reserve(static_cast<std::size_t>(slots));
    for (uint64_t slot = 0; slot < slots; ++slot) {
        const uint64_t base = segment_base(slot);
        const uint64_t end = base + superblock_.segment_size;
        SegmentHeader header;
        const SegmentState state = read_segment_header(device_, base, header);
        if (state == SegmentState::kEmpty) {
            if (!is_zero_range(base, end)) {
                corrupt("non-zero bytes in an unopened segment");
            }
            continue;
        }
        if (state == SegmentState::kInvalid) {
            if (!is_zero_range(base + kSegmentHeaderBytes, end)) {
                corrupt("torn segment header with payload");
            }
            continue;
        }
        if (header.segment_id != slot) {
            corrupt("segment id mismatch");
        }
        meta_[static_cast<std::size_t>(slot)].present = true;
        meta_[static_cast<std::size_t>(slot)].sequence = header.sequence;
        found.push_back(FoundSegment{slot, header.sequence});
        if (header.sequence >= next_sequence_) {
            next_sequence_ = header.sequence + 1;
        }
    }
    std::sort(found.begin(), found.end(), [](const FoundSegment& a, const FoundSegment& b) {
        const bool a_legacy = a.sequence == 0;
        const bool b_legacy = b.sequence == 0;
        if (a_legacy != b_legacy) {
            return a_legacy;
        }
        if (a.sequence != b.sequence) {
            return a.sequence < b.sequence;
        }
        return a.slot < b.slot;
    });

    const uint64_t covered = skip_checkpointed ? superblock_.checkpoint_sequence : 0;
    for (std::size_t i = 0; i < found.size(); ++i) {
        const bool last = i + 1 == found.size();
        const uint64_t slot = found[i].slot;
        const bool skipped = skip_checkpointed && found[i].sequence != 0 && found[i].sequence <= covered;
        if (skipped) {
            meta_[static_cast<std::size_t>(slot)].sealed = true;
            continue;
        }
        const Tail tail = replay_segment_records(slot, true);
        if (tail.torn || (tail.clean && !last)) {
            if (tail.torn && !last) {
                corrupt("torn record before the last segment");
            }
        }
        if (!last) {
            meta_[static_cast<std::size_t>(slot)].sealed = true;
            continue;
        }
        if (tail.torn || tail.clean) {
            active_segment_ = slot;
            append_offset_ = tail.pos;
            have_append_point_ = true;
            meta_[static_cast<std::size_t>(slot)].sealed = false;
            return;
        }
        meta_[static_cast<std::size_t>(slot)].sealed = true;
    }
    have_append_point_ = false;
    if (const auto free = lowest_free_slot()) {
        active_segment_ = *free;
    }
}

LogEngine::Tail LogEngine::replay_segment_records(uint64_t slot, bool apply) {
    const uint64_t base = segment_base(slot);
    const uint64_t end = base + superblock_.segment_size;
    uint64_t pos = base + kSegmentHeaderBytes;
    Tail tail;
    while (pos + kRecordHeaderBytes <= end) {
        std::array<std::byte, kRecordHeaderBytes> raw{};
        device_.read(pos, raw.data(), raw.size());
        const RecordHeader record_header = parse_header(raw);
        if (record_header.magic == 0) {
            if (!is_zero_range(pos, end)) {
                corrupt("hole in segment " + std::to_string(slot));
            }
            tail.pos = pos;
            tail.clean = true;
            return tail;
        }
        const bool lengths_ok =
            record_header.magic == kRecordMagic && record_header.key_len > 0 &&
            record_header.key_len <= kMaxKeySize && record_header.value_len <= kMaxValueSize &&
            ((record_header.flags & kFlagTombstone) == 0 || record_header.value_len == 0);
        uint64_t total = 0;
        bool fits = false;
        if (lengths_ok) {
            total = static_cast<uint64_t>(kRecordHeaderBytes) + record_header.key_len + record_header.value_len;
            fits = total <= end - pos;
        }
        bool applied = false;
        if (fits) {
            std::vector<std::byte> buf(static_cast<std::size_t>(total));
            device_.read(pos, buf.data(), buf.size());
            Record record;
            size_t consumed = 0;
            if (decode_record(buf, record, consumed) == DecodeStatus::kOk && consumed == total) {
                if (apply) {
                    meta_[static_cast<std::size_t>(slot)].used_bytes += total;
                    if ((record.flags & kFlagTombstone) != 0) {
                        forget(record.key);
                    } else {
                        remember(std::move(record.key), pos, static_cast<uint32_t>(total));
                    }
                }
                pos += total;
                applied = true;
            }
        }
        if (applied) {
            continue;
        }
        const uint64_t suffix = fits ? pos + total : pos + kRecordHeaderBytes;
        if (suffix > end || !is_zero_range(suffix, end)) {
            corrupt("record in segment " + std::to_string(slot));
        }
        zero_range(pos, end);
        tail.pos = pos;
        tail.torn = true;
        return tail;
    }
    tail.pos = pos;
    tail.packed = true;
    return tail;
}

void LogEngine::remember(std::string key, uint64_t offset, uint32_t length) {
    const uint64_t slot = slot_of(offset);
    if (const auto it = index_.find(key); it != index_.end()) {
        meta_[static_cast<std::size_t>(slot_of(it->second.offset()))].live_bytes -= it->second.length();
    }
    index_.insert_or_assign(std::move(key), IndexEntry::make(offset, length));
    meta_[static_cast<std::size_t>(slot)].live_bytes += length;
}

void LogEngine::forget(std::string_view key) {
    const auto it = index_.find(key);
    if (it == index_.end()) {
        return;
    }
    meta_[static_cast<std::size_t>(slot_of(it->second.offset()))].live_bytes -= it->second.length();
    index_.erase(it);
    cache_drop(key);
}

void LogEngine::append(std::string_view key, std::string_view value, uint32_t flags) {
    const size_t total = record_bytes(key.size(), value.size());
    ensure_room(total);
    std::vector<std::byte> buf(total);
    encode_record(buf, key, value, flags);
    device_.write(append_offset_, buf.data(), buf.size());
    const auto slot = static_cast<std::size_t>(active_segment_);
    meta_[slot].used_bytes += total;
    if ((flags & kFlagTombstone) != 0) {
        forget(key);
    } else {
        remember(std::string(key), append_offset_, static_cast<uint32_t>(total));
    }
    append_offset_ += total;
}

void LogEngine::ensure_room(std::size_t needed) {
    const uint64_t payload = superblock_.segment_size - kSegmentHeaderBytes;
    if (needed > payload) {
        throw std::invalid_argument("deepkv: record does not fit in a segment");
    }
    if (have_append_point_ &&
        append_offset_ + needed <= segment_base(active_segment_) + superblock_.segment_size) {
        return;
    }
    if (have_append_point_) {
        meta_[static_cast<std::size_t>(active_segment_)].sealed = true;
        have_append_point_ = false;
    }
    const auto slot = lowest_free_slot();
    if (!slot) {
        throw std::runtime_error("deepkv: device full");
    }
    open_segment(*slot);
}

void LogEngine::open_segment(uint64_t segment_id) {
    if (segment_id >= segment_count()) {
        throw std::runtime_error("deepkv: device full");
    }
    const uint64_t sequence = next_sequence_++;
    write_segment_header(device_, segment_base(segment_id), segment_id, sequence);
    auto& meta = meta_[static_cast<std::size_t>(segment_id)];
    meta = SegmentMeta{};
    meta.present = true;
    meta.sequence = sequence;
    superblock_.segments_opened = std::max(superblock_.segments_opened, segment_id + 1);
    superblock_.generation += 1;
    superblock_.checkpoint_sequence = 0;
    superblock_slot_ = static_cast<unsigned>((superblock_.generation - 1) % kSuperblockSlots);
    write_superblock_slot(device_, superblock_slot_, superblock_);
    active_segment_ = segment_id;
    append_offset_ = segment_base(segment_id) + kSegmentHeaderBytes;
    have_append_point_ = true;
}

void LogEngine::maybe_gc() {
    if (gc_live_percent_ == 0 || gc_running_) {
        return;
    }
    std::optional<uint64_t> victim;
    for (uint64_t slot = 0; slot < meta_.size(); ++slot) {
        const SegmentMeta& meta = meta_[static_cast<std::size_t>(slot)];
        if (!meta.present || !meta.sealed || slot == active_segment_) {
            continue;
        }
        const bool cold = meta.live_bytes == 0 ||
                          (meta.used_bytes > 0 && meta.live_bytes * 100 < meta.used_bytes * gc_live_percent_);
        if (!cold) {
            continue;
        }
        if (!victim || meta.live_bytes < meta_[static_cast<std::size_t>(*victim)].live_bytes) {
            victim = slot;
        }
    }
    if (!victim) {
        return;
    }
    uint64_t room = 0;
    if (have_append_point_) {
        room += segment_base(active_segment_) + superblock_.segment_size - append_offset_;
    }
    const uint64_t payload = superblock_.segment_size - kSegmentHeaderBytes;
    for (const auto& meta : meta_) {
        if (!meta.present) {
            room += payload;
        }
    }
    if (meta_[static_cast<std::size_t>(*victim)].live_bytes > room) {
        return;
    }
    gc_running_ = true;
    struct Reset {
        bool& flag;
        ~Reset() { flag = false; }
    } reset{gc_running_};
    std::vector<std::string> keys;
    for (const auto& [key, entry] : index_) {
        if (slot_of(entry.offset()) == *victim) {
            keys.push_back(key);
        }
    }
    for (const std::string& key : keys) {
        const auto value = get(key);
        if (!value) {
            gc_running_ = false;
            corrupt("live key missing during GC");
        }
        append(key, *value, 0);
    }
    release_segment(*victim);
}

void LogEngine::release_segment(uint64_t slot) {
    zero_range(segment_base(slot), segment_base(slot) + superblock_.segment_size);
    meta_[static_cast<std::size_t>(slot)] = SegmentMeta{};
}

void LogEngine::write_checkpoint() {
    uint64_t covered = 0;
    for (const auto& meta : meta_) {
        if (meta.present && meta.sealed && meta.sequence > covered) {
            covered = meta.sequence;
        }
    }
    if (covered == 0) {
        return;
    }
    std::vector<std::byte> blob(kCheckpointHeader);
    store_u32(blob.data() + 0, kCheckpointMagic);
    store_u32(blob.data() + 4, 0);
    store_u32(blob.data() + 12, 0);
    store_u64(blob.data() + 16, covered);
    uint32_t count = 0;
    const std::size_t budget = static_cast<std::size_t>(kSuperblockSlotBytes - kSuperblockBytes);
    for (const auto& [key, entry] : index_) {
        const uint64_t slot = slot_of(entry.offset());
        if (!meta_[static_cast<std::size_t>(slot)].sealed || meta_[static_cast<std::size_t>(slot)].sequence == 0 ||
            meta_[static_cast<std::size_t>(slot)].sequence > covered) {
            continue;
        }
        const std::size_t need = 16 + key.size();
        if (blob.size() + need > budget) {
            return;
        }
        const std::size_t at = blob.size();
        blob.resize(at + need);
        store_u32(blob.data() + at, static_cast<uint32_t>(key.size()));
        store_u32(blob.data() + at + 4, entry.length());
        store_u64(blob.data() + at + 8, entry.offset());
        std::memcpy(blob.data() + at + 16, key.data(), key.size());
        ++count;
    }
    store_u32(blob.data() + 8, count);
    const uint32_t sum = crc32(std::span<const std::byte>(blob.data() + 8, blob.size() - 8));
    store_u32(blob.data() + 4, sum);
    superblock_.checkpoint_sequence = covered;
    write_superblock_slot(device_, superblock_slot_, superblock_, blob);
}

uint64_t LogEngine::segment_count() const {
    if (superblock_.segment_size == 0 || device_.size() < superblock_.data_offset) {
        return 0;
    }
    return (device_.size() - superblock_.data_offset) / superblock_.segment_size;
}

uint64_t LogEngine::segment_base(uint64_t segment_id) const {
    return superblock_.data_offset + segment_id * superblock_.segment_size;
}

uint64_t LogEngine::slot_of(uint64_t offset) const {
    return (offset - superblock_.data_offset) / superblock_.segment_size;
}

bool LogEngine::is_zero_range(uint64_t begin, uint64_t end) const {
    std::array<std::byte, 4096> buf{};
    uint64_t pos = begin;
    while (pos < end) {
        const uint64_t n64 = std::min<uint64_t>(buf.size(), end - pos);
        const size_t n = static_cast<size_t>(n64);
        device_.read(pos, buf.data(), n);
        for (size_t i = 0; i < n; ++i) {
            if (buf[i] != std::byte{0}) {
                return false;
            }
        }
        pos += n;
    }
    return true;
}

void LogEngine::zero_range(uint64_t begin, uint64_t end) {
    std::array<std::byte, 4096> zeros{};
    uint64_t pos = begin;
    while (pos < end) {
        const uint64_t n64 = std::min<uint64_t>(zeros.size(), end - pos);
        const size_t n = static_cast<size_t>(n64);
        device_.write(pos, zeros.data(), n);
        pos += n;
    }
}

std::vector<std::string> LogEngine::scan(std::string_view prefix) const {
    std::vector<std::string> keys;
    for (const auto& [key, entry] : index_) {
        (void)entry;
        if (prefix.empty() || key.starts_with(prefix)) {
            keys.push_back(key);
        }
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

std::optional<std::string> LogEngine::cache_find(std::string_view key) const {
    if (value_cache_entries_ == 0) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < value_cache_.size(); ++i) {
        if (value_cache_[i].first != key) {
            continue;
        }
        if (i != 0) {
            auto hit = std::move(value_cache_[i]);
            value_cache_.erase(value_cache_.begin() + static_cast<std::ptrdiff_t>(i));
            value_cache_.insert(value_cache_.begin(), std::move(hit));
        }
        return value_cache_.front().second;
    }
    return std::nullopt;
}

void LogEngine::cache_store(std::string_view key, std::string_view value) const {
    if (value_cache_entries_ == 0) {
        return;
    }
    cache_drop(key);
    value_cache_.insert(value_cache_.begin(), {std::string(key), std::string(value)});
    if (value_cache_.size() > value_cache_entries_) {
        value_cache_.pop_back();
    }
}

void LogEngine::cache_drop(std::string_view key) const {
    if (value_cache_entries_ == 0) {
        return;
    }
    for (auto it = value_cache_.begin(); it != value_cache_.end(); ++it) {
        if (it->first == key) {
            value_cache_.erase(it);
            return;
        }
    }
}

std::optional<uint64_t> LogEngine::lowest_free_slot() const {
    for (uint64_t slot = 0; slot < meta_.size(); ++slot) {
        if (!meta_[static_cast<std::size_t>(slot)].present) {
            return slot;
        }
    }
    return std::nullopt;
}

}  // namespace deepkv
