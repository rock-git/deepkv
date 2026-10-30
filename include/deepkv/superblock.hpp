#pragma once

#include "deepkv/block_device.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace deepkv {

// Two 4 KiB slots live at the front of the device. A write updates one slot.
// Replay keeps the valid slot with the highest generation, so a torn write of
// the newer slot falls back to the previous one.
//
// Logical image (64 bytes, little-endian), CRC32 of those bytes with the CRC
// field forced to zero:
//   0  u32 magic 'DKVS'
//   4  u32 version
//   8  u32 crc
//  12  u32 header_bytes (64)
//  16  u64 segment_size
//  24  u64 data_offset
//  32  u64 generation
//  40  u64 segments_opened
//  48  u32 flags
//  52  u32 reserved
//  56  u64 checkpoint_sequence (0 = no checkpoint; blob follows the 64-byte header)

inline constexpr uint32_t kSuperblockMagic = 0x53564B44u;  // 'D','K','V','S'
inline constexpr uint32_t kSuperblockVersion = 1;
inline constexpr uint64_t kSuperblockSlotBytes = 4096;
inline constexpr unsigned kSuperblockSlots = 2;
inline constexpr uint64_t kDataOffset = kSuperblockSlotBytes * kSuperblockSlots;
inline constexpr std::size_t kSuperblockBytes = 64;

struct Superblock {
    uint32_t version = kSuperblockVersion;
    uint64_t segment_size = 0;
    uint64_t data_offset = kDataOffset;
    uint64_t generation = 0;
    uint64_t segments_opened = 0;
    // Sealed segments with sequence <= this are described by the checkpoint blob
    // in the same superblock slot (bytes 64..4095). Zero means full replay.
    uint64_t checkpoint_sequence = 0;
};

enum class SlotState {
    kBlank,
    kValid,
    kInvalid,
};

struct SlotRead {
    SlotState state = SlotState::kBlank;
    Superblock superblock{};
};

[[nodiscard]] SlotRead read_superblock_slot(const BlockDevice& device, unsigned slot);

// Newest valid slot. nullopt when both slots are blank.
// Throws std::runtime_error when neither slot is valid and at least one is corrupt.
[[nodiscard]] std::optional<Superblock> read_superblock(const BlockDevice& device);

// `checkpoint` is copied to byte 64 of the slot. Empty leaves that region zero.
void write_superblock_slot(BlockDevice& device,
                           unsigned slot,
                           const Superblock& superblock,
                           std::span<const std::byte> checkpoint = {});

}  // namespace deepkv
