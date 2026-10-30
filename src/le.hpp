#pragma once

#include <cstddef>
#include <cstdint>

namespace deepkv {

inline void store_u32(std::byte* dst, uint32_t value) {
    dst[0] = static_cast<std::byte>(value & 0xffu);
    dst[1] = static_cast<std::byte>((value >> 8) & 0xffu);
    dst[2] = static_cast<std::byte>((value >> 16) & 0xffu);
    dst[3] = static_cast<std::byte>((value >> 24) & 0xffu);
}

inline uint32_t load_u32(const std::byte* src) {
    return static_cast<uint32_t>(std::to_integer<unsigned char>(src[0])) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[1])) << 8) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[2])) << 16) |
           (static_cast<uint32_t>(std::to_integer<unsigned char>(src[3])) << 24);
}

inline void store_u64(std::byte* dst, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<std::byte>((value >> (8 * i)) & 0xffu);
    }
}

inline uint64_t load_u64(const std::byte* src) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(std::to_integer<unsigned char>(src[i])) << (8 * i);
    }
    return value;
}

}  // namespace deepkv
