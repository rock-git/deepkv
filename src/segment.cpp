#include "deepkv/segment.hpp"

#include "deepkv/crc32.hpp"
#include "le.hpp"

#include <span>
#include <stdexcept>
#include <vector>

namespace deepkv {
namespace {

constexpr std::size_t kCrcOffset = 4;

bool all_zero(std::span<const std::byte> bytes) {
    for (std::byte byte : bytes) {
        if (byte != std::byte{0}) {
            return false;
        }
    }
    return true;
}

}  // namespace

SegmentState read_segment_header(const BlockDevice& device, uint64_t offset, SegmentHeader& out) {
    std::vector<std::byte> raw(static_cast<std::size_t>(kSegmentHeaderBytes));
    device.read(offset, raw.data(), raw.size());
    if (all_zero(raw)) {
        return SegmentState::kEmpty;
    }
    const uint32_t magic = load_u32(raw.data());
    const uint32_t stored = load_u32(raw.data() + kCrcOffset);
    const uint32_t actual = crc32_excluding(raw, kCrcOffset);
    if (magic != kSegmentMagic || stored != actual) {
        return SegmentState::kInvalid;
    }
    out.segment_id = load_u64(raw.data() + 8);
    out.sequence = load_u64(raw.data() + 24);
    return SegmentState::kValid;
}

void write_segment_header(BlockDevice& device, uint64_t offset, uint64_t segment_id, uint64_t sequence) {
    std::vector<std::byte> raw(static_cast<std::size_t>(kSegmentHeaderBytes));
    store_u32(raw.data() + 0, kSegmentMagic);
    store_u32(raw.data() + 4, 0);
    store_u64(raw.data() + 8, segment_id);
    store_u64(raw.data() + 24, sequence);
    const uint32_t sum = crc32_excluding(raw, kCrcOffset);
    store_u32(raw.data() + kCrcOffset, sum);
    device.write(offset, raw.data(), raw.size());
}

}  // namespace deepkv
