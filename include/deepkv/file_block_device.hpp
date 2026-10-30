#pragma once

#include "deepkv/block_device.hpp"

#include <cstdint>
#include <filesystem>

namespace deepkv {

// File-backed BlockDevice for CI and local development (no NVMe, no SPDK).
//
// If `path` does not exist, it is created and sized to `create_size` bytes
// (posix_fallocate, or a sparse ftruncate only when fallocate is unsupported).
// The new directory entry is fsynced. An existing file is opened at its current
// length and is never truncated, so a restarted engine can replay it.
class FileBlockDevice final : public BlockDevice {
 public:
    FileBlockDevice(std::filesystem::path path, uint64_t create_size);
    ~FileBlockDevice() override;

    FileBlockDevice(const FileBlockDevice&) = delete;
    FileBlockDevice& operator=(const FileBlockDevice&) = delete;
    FileBlockDevice(FileBlockDevice&&) noexcept;
    FileBlockDevice& operator=(FileBlockDevice&&) noexcept;

    void read(uint64_t offset, void* buf, size_t length) const override;
    void write(uint64_t offset, const void* buf, size_t length) override;
    void sync() override;
    [[nodiscard]] uint64_t size() const override;
    void close() noexcept override;

 private:
    void ensure_open() const;
    void preallocate(uint64_t bytes);

    std::filesystem::path path_;
    int fd_ = -1;
    uint64_t size_ = 0;
};

}  // namespace deepkv
