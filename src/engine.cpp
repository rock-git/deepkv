#include "deepkv/engine.hpp"

#include "deepkv/record.hpp"

#include <array>
#include <stdexcept>
#include <utility>
#include <vector>

namespace deepkv {
namespace {

void check_key(std::string_view key) {
    if (key.empty() || key.size() > kMaxKeySize) {
        throw std::invalid_argument("deepkv: key must be 1..65536 bytes");
    }
}

[[noreturn]] void corrupt(uint64_t offset, const char* why) {
    throw std::runtime_error("deepkv: " + std::string(why) + " at offset " + std::to_string(offset));
}

}  // namespace

Engine::Engine(BlockDevice& device) : device_(device) { replay(); }

void Engine::put(std::string_view key, std::string_view value) {
    check_key(key);
    if (value.size() > kMaxValueSize) {
        throw std::invalid_argument("deepkv: value exceeds 1 MiB");
    }
    append(key, value, 0);
}

std::optional<std::string> Engine::get(std::string_view key) const {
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
        corrupt(it->second.offset, "crc mismatch while reading");
    }
    return std::move(record.value);
}

bool Engine::erase(std::string_view key) {
    check_key(key);
    if (index_.find(key) == index_.end()) {
        return false;
    }
    append(key, {}, kFlagTombstone);
    return true;
}

void Engine::flush() { device_.sync(); }

void Engine::replay() {
    tail_ = 0;
    index_.clear();
    while (tail_ + kRecordHeaderBytes <= device_.size()) {
        std::array<std::byte, kRecordHeaderBytes> raw{};
        device_.read(tail_, raw.data(), raw.size());
        const RecordHeader header = parse_header(raw);
        if (header.magic == 0) {
            break;
        }
        if (header.magic != kRecordMagic || header.key_len == 0 || header.key_len > kMaxKeySize ||
            header.value_len > kMaxValueSize) {
            corrupt(tail_, "bad record header");
        }
        if ((header.flags & kFlagTombstone) != 0 && header.value_len != 0) {
            corrupt(tail_, "bad tombstone");
        }
        const uint64_t total =
            static_cast<uint64_t>(kRecordHeaderBytes) + header.key_len + header.value_len;
        if (total > device_.size() - tail_) {
            corrupt(tail_, "truncated record");
        }
        std::vector<std::byte> buf(static_cast<size_t>(total));
        device_.read(tail_, buf.data(), buf.size());
        Record record;
        size_t consumed = 0;
        if (decode_record(buf, record, consumed) != DecodeStatus::kOk || consumed != total) {
            corrupt(tail_, "crc mismatch");
        }
        if ((record.flags & kFlagTombstone) != 0) {
            index_.erase(record.key);
        } else {
            index_.insert_or_assign(std::move(record.key),
                                    IndexEntry{tail_, static_cast<uint32_t>(total)});
        }
        tail_ += total;
    }
}

void Engine::append(std::string_view key, std::string_view value, uint32_t flags) {
    const size_t total = record_bytes(key.size(), value.size());
    if (tail_ > device_.size() || total > device_.size() - tail_) {
        throw std::runtime_error("deepkv: device full");
    }
    std::vector<std::byte> buf(total);
    encode_record(buf, key, value, flags);
    device_.write(tail_, buf.data(), buf.size());
    if ((flags & kFlagTombstone) != 0) {
        if (const auto it = index_.find(key); it != index_.end()) {
            index_.erase(it);
        }
    } else {
        index_.insert_or_assign(std::string(key), IndexEntry{tail_, static_cast<uint32_t>(total)});
    }
    tail_ += total;
}

}  // namespace deepkv
