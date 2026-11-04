#pragma once

#include "deepkv/block_device.hpp"
#include "deepkv/io_queue.hpp"

#include <cstdint>
#include <deque>

namespace deepkv {

// File-backend stand-in for an SPDK qpair. submit performs the I/O immediately
// and parks a successful completion for poll(). I/O errors propagate from submit
// and do not enqueue a completion. One reactor thread uses a given queue.
class FileIoQueue final : public IoQueue {
 public:
    explicit FileIoQueue(BlockDevice& device);

    uint64_t submit_read(uint64_t offset, void* buf, size_t length) override;
    uint64_t submit_write(uint64_t offset, const void* buf, size_t length) override;
    std::optional<IoCompletion> poll() override;
    void sync() override;

 private:
    uint64_t push_success();

    BlockDevice& device_;
    std::deque<IoCompletion> ready_;
    uint64_t next_id_ = 1;
};

}  // namespace deepkv
