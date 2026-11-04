#include "deepkv/file_io_queue.hpp"

namespace deepkv {

FileIoQueue::FileIoQueue(BlockDevice& device) : device_(device) {}

uint64_t FileIoQueue::submit_read(uint64_t offset, void* buf, size_t length) {
    device_.read(offset, buf, length);
    return push_success();
}

uint64_t FileIoQueue::submit_write(uint64_t offset, const void* buf, size_t length) {
    device_.write(offset, buf, length);
    return push_success();
}

void FileIoQueue::sync() { device_.sync(); }

std::optional<IoCompletion> FileIoQueue::poll() {
    if (ready_.empty()) {
        return std::nullopt;
    }
    const IoCompletion done = ready_.front();
    ready_.pop_front();
    return done;
}

uint64_t FileIoQueue::push_success() {
    const uint64_t id = next_id_++;
    ready_.push_back(IoCompletion{id, 0});
    return id;
}

}  // namespace deepkv
