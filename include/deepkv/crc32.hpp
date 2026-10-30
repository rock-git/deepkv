#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace deepkv {

// ISO-HDLC (zlib) CRC32.
[[nodiscard]] uint32_t crc32(std::span<const std::byte> data);

// CRC of `bytes` with the 4-byte little-endian field at `crc_offset` treated as zero.
[[nodiscard]] uint32_t crc32_excluding(std::span<const std::byte> bytes, std::size_t crc_offset);

}  // namespace deepkv
