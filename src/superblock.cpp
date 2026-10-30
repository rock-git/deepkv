#include "deepkv/superblock.hpp"

#include "deepkv/crc32.hpp"
#include "le.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>

namespace deepkv {
namespace {

constexpr std::size_t kCrcOffset = 8;

bool all_zero(std::span<const std::byte> bytes) {
    for (std::byte byte : bytes) {
        if (byte != std::byte{0}) {
            return false;
        }
    }
    return true;
}

Superblock decode(std::span<const std::byte> bytes) {
    Superblock superblock;
    superblock.version = load_u32(bytes.data() + 4);
    superblock.segment_size = load_u64(bytes.data() + 16);
    superblock.data_offset = load_u64(bytes.data() + 24);
    superblock.generation = load_u64(bytes.data() + 32);
    superblock.segments_opened = load_u64(bytes.data() + 40);
    superblock.checkpoint_sequence = load_u64(bytes.data() + 56);
    return superblock;
}

}  // namespace

SlotRead read_superblock_slot(const BlockDevice& device, unsigned slot) {
    if (slot >= kSuperblockSlots) {
        throw std::invalid_argument("deepkv: superblock slot out of range");
    }
    const uint64_t offset = static_cast<uint64_t>(slot) * kSuperblockSlotBytes;
    std::vector<std::byte> raw(kSuperblockBytes);
    device.read(offset, raw.data(), raw.size());
    SlotRead result;
    if (all_zero(raw)) {
        result.state = SlotState::kBlank;
        return result;
    }
    const uint32_t magic = load_u32(raw.data());
    const uint32_t stored = load_u32(raw.data() + kCrcOffset);
    const uint32_t header_bytes = load_u32(raw.data() + 12);
    const uint32_t actual = crc32_excluding(raw, kCrcOffset);
    if (magic != kSuperblockMagic || header_bytes != kSuperblockBytes || stored != actual) {
        result.state = SlotState::kInvalid;
        return result;
    }
    result.state = SlotState::kValid;
    result.superblock = decode(raw);
    if (result.superblock.version != kSuperblockVersion) {
        result.state = SlotState::kInvalid;
        result.superblock = {};
    }
    return result;
}

std::optional<Superblock> read_superblock(const BlockDevice& device) {
    if (device.size() < kDataOffset) {
        throw std::runtime_error("deepkv: device is smaller than the superblock");
    }
    std::optional<Superblock> best;
    bool invalid = false;
    for (unsigned slot = 0; slot < kSuperblockSlots; ++slot) {
        const SlotRead read = read_superblock_slot(device, slot);
        if (read.state == SlotState::kInvalid) {
            invalid = true;
            continue;
        }
        if (read.state == SlotState::kValid &&
            (!best || read.superblock.generation >= best->generation)) {
            best = read.superblock;
        }
    }
    if (best) {
        return best;
    }
    if (invalid) {
        throw std::runtime_error("deepkv: superblock is corrupt");
    }
    return std::nullopt;
}

void write_superblock_slot(BlockDevice& device,
                           unsigned slot,
                           const Superblock& superblock,
                           std::span<const std::byte> checkpoint) {
    if (slot >= kSuperblockSlots) {
        throw std::invalid_argument("deepkv: superblock slot out of range");
    }
    if (superblock.version != kSuperblockVersion) {
        throw std::invalid_argument("deepkv: unsupported superblock version");
    }
    std::vector<std::byte> slot_bytes(static_cast<std::size_t>(kSuperblockSlotBytes));
    store_u32(slot_bytes.data() + 0, kSuperblockMagic);
    store_u32(slot_bytes.data() + 4, superblock.version);
    store_u32(slot_bytes.data() + 8, 0);
    store_u32(slot_bytes.data() + 12, static_cast<uint32_t>(kSuperblockBytes));
    store_u64(slot_bytes.data() + 16, superblock.segment_size);
    store_u64(slot_bytes.data() + 24, superblock.data_offset);
    store_u64(slot_bytes.data() + 32, superblock.generation);
    store_u64(slot_bytes.data() + 40, superblock.segments_opened);
    store_u64(slot_bytes.data() + 56, superblock.checkpoint_sequence);
    if (checkpoint.size() > kSuperblockSlotBytes - kSuperblockBytes) {
        throw std::invalid_argument("deepkv: checkpoint does not fit in the superblock slot");
    }
    if (!checkpoint.empty()) {
        std::copy(checkpoint.begin(), checkpoint.end(), slot_bytes.begin() + static_cast<std::ptrdiff_t>(kSuperblockBytes));
    }
    const uint32_t sum = crc32_excluding(std::span<const std::byte>(slot_bytes.data(), kSuperblockBytes),
                                        kCrcOffset);
    store_u32(slot_bytes.data() + kCrcOffset, sum);
    const uint64_t offset = static_cast<uint64_t>(slot) * kSuperblockSlotBytes;
    device.write(offset, slot_bytes.data(), slot_bytes.size());
}

}  // namespace deepkv
