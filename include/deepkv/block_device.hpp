#pragma once

#include <cstddef>
#include <cstdint>

namespace deepkv {

// Synchronous byte-addressed block device.
//
// Phase 0 keeps this blocking on purpose. Write completion is the visibility
// point: after write() returns, a later read() of those bytes must observe
// them, with no separate sync(). sync() is only for durability across a crash.
//
// Offsets and lengths are bytes, not LBAs. An SPDK backend can implement this
// same contract and translate to sectors internally (alignment rules would live
// there). Async completions can be added later without changing Put/Get.
class BlockDevice {
 public:
    virtual ~BlockDevice() = default;

    BlockDevice(const BlockDevice&) = delete;
    BlockDevice& operator=(const BlockDevice&) = delete;
    BlockDevice(BlockDevice&&) = delete;
    BlockDevice& operator=(BlockDevice&&) = delete;

    virtual void read(uint64_t offset, void* buf, size_t length) const = 0;
    virtual void write(uint64_t offset, const void* buf, size_t length) = 0;

    // Flush to stable storage. Not required for read-after-write visibility.
    virtual void sync() = 0;

    [[nodiscard]] virtual uint64_t size() const = 0;

    // Granularity of reactor windows. File devices are byte-addressed (1).
    // An NVMe namespace returns its sector size so shards do not share an LBA.
    [[nodiscard]] virtual uint32_t io_alignment() const { return 1; }

    // Release the underlying device. Further I/O must fail.
    virtual void close() noexcept = 0;

 protected:
    BlockDevice() = default;
};

}  // namespace deepkv
