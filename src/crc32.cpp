#include "deepkv/crc32.hpp"

#include "le.hpp"

#include <stdexcept>
#include <vector>

namespace deepkv {

uint32_t crc32(std::span<const std::byte> data) {
    uint32_t crc = 0xffffffffu;
    for (std::byte byte : data) {
        crc ^= static_cast<uint32_t>(std::to_integer<unsigned char>(byte));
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

uint32_t crc32_excluding(std::span<const std::byte> bytes, std::size_t crc_offset) {
    if (crc_offset > bytes.size() || bytes.size() - crc_offset < 4) {
        throw std::invalid_argument("deepkv: crc field is outside the buffer");
    }
    std::vector<std::byte> copy(bytes.begin(), bytes.end());
    store_u32(copy.data() + crc_offset, 0);
    return crc32(copy);
}

}  // namespace deepkv
