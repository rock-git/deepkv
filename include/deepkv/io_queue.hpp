#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace deepkv {

// One completed read or write. status 0 is success; otherwise an errno value.
// SPDK qpairs can use the same shape later. Phase 3's file queue completes inline.
struct IoCompletion {
    uint64_t id = 0;
    int status = 0;
};

// Per-reactor submission queue. submit returns an id; poll observes completions.
// A caller may poll before the operation is finished and receive nullopt.
class IoQueue {
 public:
    virtual ~IoQueue() = default;

    IoQueue(const IoQueue&) = delete;
    IoQueue& operator=(const IoQueue&) = delete;
    IoQueue(IoQueue&&) = delete;
    IoQueue& operator=(IoQueue&&) = delete;

    virtual uint64_t submit_read(uint64_t offset, void* buf, size_t length) = 0;
    virtual uint64_t submit_write(uint64_t offset, const void* buf, size_t length) = 0;
    virtual std::optional<IoCompletion> poll() = 0;

 protected:
    IoQueue() = default;
};

}  // namespace deepkv
