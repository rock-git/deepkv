#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace deepkv {

// On-disk record, little-endian:
//   0  u32 magic 'DKV1'
//   4  u32 crc32 (ISO-HDLC) of bytes [8, end of record)
//   8  u32 key_len
//  12  u32 value_len
//  16  u32 flags (bit 0 = tombstone)
//  20  key bytes, then value bytes
//
// A header whose magic is zero is the unwritten tail of a preallocated device.

inline constexpr uint32_t kRecordMagic = 0x31564B44u;  // 'D','K','V','1'
inline constexpr std::size_t kRecordHeaderBytes = 20;
inline constexpr uint32_t kMaxKeySize = 64u * 1024u;
inline constexpr uint32_t kMaxValueSize = 1u << 20;  // 1 MiB
inline constexpr uint32_t kFlagTombstone = 1u;

constexpr std::size_t record_bytes(std::size_t key_len, std::size_t value_len) {
    return kRecordHeaderBytes + key_len + value_len;
}

struct RecordHeader {
    uint32_t magic = 0;
    uint32_t crc = 0;
    uint32_t key_len = 0;
    uint32_t value_len = 0;
    uint32_t flags = 0;
};

struct Record {
    uint32_t flags = 0;
    std::string key;
    std::string value;
};

enum class DecodeStatus {
    kOk,
    kEnd,      // zero magic: clean end of the append log
    kCorrupt,  // bad magic, length, or CRC
};

// Requires at least kRecordHeaderBytes. Throws std::invalid_argument otherwise.
RecordHeader parse_header(std::span<const std::byte> bytes);

// Throws std::invalid_argument on an illegal key/value/flags or a short buffer.
void encode_record(std::span<std::byte> dest,
                   std::string_view key,
                   std::string_view value,
                   uint32_t flags);

// Decodes one record at the start of `buffer`. On kOk, `consumed` is the
// on-disk size. Extra bytes past the record are ignored.
DecodeStatus decode_record(std::span<const std::byte> buffer, Record& out, std::size_t& consumed);

}  // namespace deepkv
