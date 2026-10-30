#include "deepkv/record.hpp"

#include <cstring>
#include <stdexcept>

namespace deepkv {
namespace {

void store_u32(std::byte* dst, uint32_t value) {
    dst[0] = static_cast<std::byte>(value & 0xffu);
    dst[1] = static_cast<std::byte>((value >> 8) & 0xffu);
    dst[2] = static_cast<std::byte>((value >> 16) & 0xffu);
    dst[3] = static_cast<std::byte>((value >> 24) & 0xffu);
}

uint32_t load_u32(const std::byte* src) {
    return static_cast<uint32_t>(std::to_integer<unsigned char>(src[0])) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[1])) << 8) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[2])) << 16) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[3])) << 24);
}

// ISO-HDLC / zlib polynomial, reflected. Bit-at-a-time is enough for Phase 0
// (values are at most 1 MiB and the engine is single-threaded).
uint32_t crc32(const std::byte* data, size_t len) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(std::to_integer<unsigned char>(data[i]));
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t lsb = crc & 1u;
            crc >>= 1;
            if (lsb != 0) {
                crc ^= 0xedb88320u;
            }
        }
    }
    return ~crc;
}

void validate(std::string_view key, std::string_view value, uint32_t flags) {
    if (key.empty() || key.size() > kMaxKeySize) {
        throw std::invalid_argument("deepkv: key must be 1..65536 bytes");
    }
    if (value.size() > kMaxValueSize) {
        throw std::invalid_argument("deepkv: value exceeds 1 MiB");
    }
    if ((flags & kFlagTombstone) != 0 && !value.empty()) {
        throw std::invalid_argument("deepkv: tombstone record must have an empty value");
    }
}

void copy_bytes(std::byte* dst, const void* src, size_t n) {
    if (n == 0) {
        return;
    }
    std::memcpy(dst, src, n);
}

}  // namespace

RecordHeader parse_header(std::span<const std::byte> bytes) {
    if (bytes.size() < kRecordHeaderBytes) {
        throw std::invalid_argument("deepkv: record header is truncated");
    }
    RecordHeader header;
    header.magic = load_u32(bytes.data());
    header.crc = load_u32(bytes.data() + 4);
    header.key_len = load_u32(bytes.data() + 8);
    header.value_len = load_u32(bytes.data() + 12);
    header.flags = load_u32(bytes.data() + 16);
    return header;
}

void encode_record(std::span<std::byte> dest,
                   std::string_view key,
                   std::string_view value,
                   uint32_t flags) {
    validate(key, value, flags);
    const size_t total = record_bytes(key.size(), value.size());
    if (dest.size() < total) {
        throw std::invalid_argument("deepkv: record buffer is too small");
    }
    store_u32(dest.data() + 0, kRecordMagic);
    store_u32(dest.data() + 4, 0);
    store_u32(dest.data() + 8, static_cast<uint32_t>(key.size()));
    store_u32(dest.data() + 12, static_cast<uint32_t>(value.size()));
    store_u32(dest.data() + 16, flags);
    copy_bytes(dest.data() + kRecordHeaderBytes, key.data(), key.size());
    copy_bytes(dest.data() + kRecordHeaderBytes + key.size(), value.data(), value.size());
    const uint32_t sum = crc32(dest.data() + 8, total - 8);
    store_u32(dest.data() + 4, sum);
}

DecodeStatus decode_record(std::span<const std::byte> buffer, Record& out, std::size_t& consumed) {
    if (buffer.size() < kRecordHeaderBytes) {
        return DecodeStatus::kCorrupt;
    }
    const RecordHeader header = parse_header(buffer);
    if (header.magic == 0) {
        return DecodeStatus::kEnd;
    }
    if (header.magic != kRecordMagic || header.key_len == 0 || header.key_len > kMaxKeySize ||
        header.value_len > kMaxValueSize) {
        return DecodeStatus::kCorrupt;
    }
    if ((header.flags & kFlagTombstone) != 0 && header.value_len != 0) {
        return DecodeStatus::kCorrupt;
    }
    const size_t total = record_bytes(header.key_len, header.value_len);
    if (buffer.size() < total) {
        return DecodeStatus::kCorrupt;
    }
    const uint32_t actual = crc32(buffer.data() + 8, total - 8);
    if (actual != header.crc) {
        return DecodeStatus::kCorrupt;
    }
    out.flags = header.flags;
    out.key.resize(header.key_len);
    out.value.resize(header.value_len);
    copy_bytes(reinterpret_cast<std::byte*>(out.key.data()), buffer.data() + kRecordHeaderBytes,
               header.key_len);
    copy_bytes(reinterpret_cast<std::byte*>(out.value.data()),
               buffer.data() + kRecordHeaderBytes + header.key_len, header.value_len);
    consumed = total;
    return DecodeStatus::kOk;
}

}  // namespace deepkv
