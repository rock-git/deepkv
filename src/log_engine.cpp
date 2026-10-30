#include "deepkv/log_engine.hpp"

#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace deepkv {
namespace {

constexpr uint64_t kMinSegmentSize = kSegmentHeaderBytes + kRecordHeaderBytes + 1;

[[noreturn]] void corrupt(const std::string& why) {
    throw std::runtime_error("deepkv: " + why);
}

void check_key(std::string_view key) {
    if (key.empty() || key.size() > kMaxKeySize) {
        throw std::invalid_argument("deepkv: key must be 1..65536 bytes");
    }
}

}  // namespace

LogEngine::LogEngine(BlockDevice& device, Options options) : device_(device) { recover(options); }

void LogEngine::put(std::string_view key, std::string_view value) {
    check_key(key);
    if (value.size() > kMaxValueSize) {
        throw std::invalid_argument("deepkv: value exceeds 1 MiB");
    }
    append(key, value, 0);
}

std::optional<std::string> LogEngine::get(std::string_view key) const {
    check_key(key);
    const auto it = index_.find(key);
    if (it == index_.end()) {
        return std::nullopt;
    }
    std::vector<std::byte> buf(it->second.length);
    device_.read(it->second.offset, buf.data(), buf.size());
    Record record;
    size_t consumed = 0;
    if (decode_record(buf, record, consumed) != DecodeStatus::kOk || consumed != buf.size()) {
        corrupt("crc mismatch while reading");
    }
    return std::move(record.value);
}

bool LogEngine::erase(std::string_view key) {
    check_key(key);
    if (index_.find(key) == index_.end()) {
        return false;
    }
    append(key, {}, kFlagTombstone);
    return true;
}

void LogEngine::flush() { device_.sync(); }

void LogEngine::recover(const Options& options) {
    if (auto existing = read_superblock(device_)) {
        superblock_ = *existing;
        if (superblock_.data_offset != kDataOffset || superblock_.segment_size < kMinSegmentSize) {
            corrupt("unsupported superblock geometry");
        }
    } else {
        format(options);
    }
    replay();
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
    write_superblock_slot(device_, 0, superblock_);
    write_superblock_slot(device_, 1, superblock_);
}

void LogEngine::replay() {
    index_.clear();
    have_append_point_ = false;
    active_segment_ = 0;
    const uint64_t segments = segment_count();
    for (uint64_t id = 0; id < segments; ++id) {
        const uint64_t base = segment_base(id);
        const uint64_t end = base + superblock_.segment_size;
        SegmentHeader header;
        const SegmentState state = read_segment_header(device_, base, header);
        if (state == SegmentState::kEmpty) {
            if (!is_zero_range(base, end)) {
                corrupt("non-zero bytes in an unopened segment");
            }
            active_segment_ = id;
            have_append_point_ = false;
            return;
        }
        if (state == SegmentState::kInvalid) {
            if (!is_zero_range(base + kSegmentHeaderBytes, end)) {
                corrupt("torn segment header with payload");
            }
            active_segment_ = id;
            have_append_point_ = false;
            return;
        }
        if (header.segment_id != id) {
            corrupt("segment id mismatch");
        }

        uint64_t pos = base + kSegmentHeaderBytes;
        bool sealed_slack = false;
        while (pos + kRecordHeaderBytes <= end) {
            std::array<std::byte, kRecordHeaderBytes> raw{};
            device_.read(pos, raw.data(), raw.size());
            const RecordHeader record_header = parse_header(raw);
            if (record_header.magic == 0) {
                if (!is_zero_range(pos, end)) {
                    corrupt("hole in segment " + std::to_string(id));
                }
                if (next_segment_committed(id)) {
                    sealed_slack = true;
                    break;
                }
                active_segment_ = id;
                append_offset_ = pos;
                have_append_point_ = true;
                return;
            }

            const bool lengths_ok =
                record_header.magic == kRecordMagic && record_header.key_len > 0 &&
                record_header.key_len <= kMaxKeySize && record_header.value_len <= kMaxValueSize &&
                ((record_header.flags & kFlagTombstone) == 0 || record_header.value_len == 0);
            uint64_t total = 0;
            bool fits = false;
            if (lengths_ok) {
                total = static_cast<uint64_t>(kRecordHeaderBytes) + record_header.key_len +
                        record_header.value_len;
                fits = total <= end - pos;
            }
            bool applied = false;
            if (fits) {
                std::vector<std::byte> buf(static_cast<std::size_t>(total));
                device_.read(pos, buf.data(), buf.size());
                Record record;
                size_t consumed = 0;
                if (decode_record(buf, record, consumed) == DecodeStatus::kOk && consumed == total) {
                    if ((record.flags & kFlagTombstone) != 0) {
                        index_.erase(record.key);
                    } else {
                        index_.insert_or_assign(std::move(record.key),
                                                IndexEntry{pos, static_cast<uint32_t>(total)});
                    }
                    pos += total;
                    applied = true;
                }
            }
            if (applied) {
                continue;
            }

            const uint64_t suffix = fits ? pos + total : pos + kRecordHeaderBytes;
            if (suffix > end || !is_zero_range(suffix, end) || next_segment_committed(id)) {
                corrupt("record in segment " + std::to_string(id));
            }
            zero_range(pos, end);
            active_segment_ = id;
            append_offset_ = pos;
            have_append_point_ = true;
            return;
        }
        if (sealed_slack) {
            continue;
        }
        // Segment is packed. The next iteration either replays the following
        // segment or notices that this was the last one.
        active_segment_ = id + 1;
        have_append_point_ = false;
    }
}

void LogEngine::append(std::string_view key, std::string_view value, uint32_t flags) {
    const size_t total = record_bytes(key.size(), value.size());
    ensure_room(total);
    std::vector<std::byte> buf(total);
    encode_record(buf, key, value, flags);
    device_.write(append_offset_, buf.data(), buf.size());
    if ((flags & kFlagTombstone) != 0) {
        if (const auto it = index_.find(key); it != index_.end()) {
            index_.erase(it);
        }
    } else {
        index_.insert_or_assign(std::string(key),
                                IndexEntry{append_offset_, static_cast<uint32_t>(total)});
    }
    append_offset_ += total;
}

void LogEngine::ensure_room(std::size_t needed) {
    const uint64_t payload = superblock_.segment_size - kSegmentHeaderBytes;
    if (needed > payload) {
        throw std::invalid_argument("deepkv: record does not fit in a segment");
    }
    if (have_append_point_ && append_offset_ + needed <= segment_base(active_segment_) + superblock_.segment_size) {
        return;
    }
    const uint64_t id = have_append_point_ ? active_segment_ + 1 : active_segment_;
    open_segment(id);
}

void LogEngine::open_segment(uint64_t segment_id) {
    if (segment_id >= segment_count()) {
        throw std::runtime_error("deepkv: device full");
    }
    const uint64_t base = segment_base(segment_id);
    write_segment_header(device_, base, segment_id);
    superblock_.segments_opened = segment_id + 1;
    superblock_.generation += 1;
    const unsigned slot = static_cast<unsigned>((superblock_.generation - 1) % kSuperblockSlots);
    write_superblock_slot(device_, slot, superblock_);
    active_segment_ = segment_id;
    append_offset_ = base + kSegmentHeaderBytes;
    have_append_point_ = true;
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

bool LogEngine::next_segment_committed(uint64_t segment_id) const {
    if (segment_id + 1 >= segment_count()) {
        return false;
    }
    SegmentHeader header;
    const SegmentState state = read_segment_header(device_, segment_base(segment_id + 1), header);
    if (state == SegmentState::kValid) {
        return true;
    }
    if (state == SegmentState::kInvalid) {
        const uint64_t base = segment_base(segment_id + 1);
        if (!is_zero_range(base + kSegmentHeaderBytes, base + superblock_.segment_size)) {
            corrupt("torn segment header with payload");
        }
    }
    return false;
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

}  // namespace deepkv
