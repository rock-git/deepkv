#pragma once

#include "deepkv/block_device.hpp"

#include <cstdint>

namespace deepkv {

// Fixed-size segment. 64-byte header, then packed records (see record.hpp).
//
//   0  u32 magic 'DKVG'
//   4  u32 crc (header bytes with this field forced to zero)
//   8  u64 segment_id
//  16  u32 flags
//  20  u32 reserved
//  24  u64 reserved
//  32..63 zero

inline constexpr uint32_t kSegmentMagic = 0x47564B44u;  // 'D','K','V','G'
inline constexpr uint64_t kSegmentHeaderBytes = 64;

struct SegmentHeader {
    uint64_t segment_id = 0;
    // Monotonic order. Zero means a legacy segment ordered by its slot index.
    uint64_t sequence = 0;
};

enum class SegmentState {
    kEmpty,    // header is all zeros: segment was never opened
    kValid,
    kInvalid,  // non-zero but magic or CRC does not check
};

// On anything other than kValid, `out` is left unchanged.
[[nodiscard]] SegmentState read_segment_header(const BlockDevice& device,
                                              uint64_t offset,
                                              SegmentHeader& out);

void write_segment_header(BlockDevice& device, uint64_t offset, uint64_t segment_id, uint64_t sequence = 0);

}  // namespace deepkv
