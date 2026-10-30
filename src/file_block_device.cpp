#include "deepkv/file_block_device.hpp"

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace deepkv {
namespace {

void check_range(uint64_t offset, size_t length, uint64_t size, const char* what) {
    if (offset > size || length > size - offset) {
        throw std::out_of_range(std::string("deepkv: ") + what + " past end of device");
    }
}

off_t to_offset(uint64_t offset) {
    if (offset > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) {
        throw std::out_of_range("deepkv: offset does not fit in off_t");
    }
    return static_cast<off_t>(offset);
}

void read_full(int fd, uint64_t offset, void* buf, size_t length) {
    auto* out = static_cast<std::byte*>(buf);
    size_t done = 0;
    while (done < length) {
        const ssize_t n = ::pread(fd, out + done, length - done, to_offset(offset + done));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "deepkv: pread");
        }
        if (n == 0) {
            throw std::runtime_error("deepkv: short read");
        }
        done += static_cast<size_t>(n);
    }
}

void fsync_fd(int fd, const char* what) {
    while (::fsync(fd) != 0) {
        if (errno == EINTR) {
            continue;
        }
        throw std::system_error(errno, std::generic_category(), what);
    }
}

// Directory entry durability. fsync(file) does not persist the name in the parent.
void fsync_parent_directory(const std::filesystem::path& path) {
    const std::filesystem::path parent = path.parent_path().empty() ? std::filesystem::path(".") : path.parent_path();
    const int dirfd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirfd < 0) {
        throw std::system_error(errno, std::generic_category(), "deepkv: open parent directory");
    }
    try {
        fsync_fd(dirfd, "deepkv: fsync parent directory");
    } catch (...) {
        ::close(dirfd);
        throw;
    }
    ::close(dirfd);
}

bool fallocate_unsupported(int rc) {
    return rc == EOPNOTSUPP || rc == ENOSYS || rc == ENOTSUP;
}

void write_full(int fd, uint64_t offset, const void* buf, size_t length) {
    const auto* in = static_cast<const std::byte*>(buf);
    size_t done = 0;
    while (done < length) {
        const ssize_t n = ::pwrite(fd, in + done, length - done, to_offset(offset + done));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "deepkv: pwrite");
        }
        if (n == 0) {
            throw std::runtime_error("deepkv: short write");
        }
        done += static_cast<size_t>(n);
    }
}

}  // namespace

FileBlockDevice::FileBlockDevice(std::filesystem::path path, uint64_t create_size)
    : path_(std::move(path)) {
    if (path_.empty()) {
        throw std::invalid_argument("deepkv: empty device path");
    }
    const bool existed = std::filesystem::exists(path_);
    fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd_ < 0) {
        throw std::system_error(errno, std::generic_category(), "deepkv: open " + path_.string());
    }
    try {
        if (!existed) {
            if (create_size == 0) {
                throw std::invalid_argument("deepkv: create_size must be > 0");
            }
            preallocate(create_size);
            size_ = create_size;
            fsync_fd(fd_, "deepkv: fsync");
            fsync_parent_directory(path_);
        } else {
            struct stat st {};
            if (::fstat(fd_, &st) != 0) {
                throw std::system_error(errno, std::generic_category(), "deepkv: fstat " + path_.string());
            }
            if (st.st_size < 0) {
                throw std::runtime_error("deepkv: negative file size");
            }
            size_ = static_cast<uint64_t>(st.st_size);
        }
    } catch (...) {
        ::close(fd_);
        fd_ = -1;
        if (!existed) {
            std::error_code ec;
            std::filesystem::remove(path_, ec);
        }
        throw;
    }
}

FileBlockDevice::~FileBlockDevice() { close(); }

FileBlockDevice::FileBlockDevice(FileBlockDevice&& other) noexcept
    : path_(std::move(other.path_)), fd_(other.fd_), size_(other.size_) {
    other.fd_ = -1;
    other.size_ = 0;
}

FileBlockDevice& FileBlockDevice::operator=(FileBlockDevice&& other) noexcept {
    if (this != &other) {
        close();
        path_ = std::move(other.path_);
        fd_ = other.fd_;
        size_ = other.size_;
        other.fd_ = -1;
        other.size_ = 0;
    }
    return *this;
}

void FileBlockDevice::read(uint64_t offset, void* buf, size_t length) const {
    ensure_open();
    if (length == 0) {
        return;
    }
    check_range(offset, length, size_, "read");
    read_full(fd_, offset, buf, length);
}

void FileBlockDevice::write(uint64_t offset, const void* buf, size_t length) {
    ensure_open();
    if (length == 0) {
        return;
    }
    check_range(offset, length, size_, "write");
    write_full(fd_, offset, buf, length);
}

void FileBlockDevice::sync() {
    ensure_open();
    if (::fsync(fd_) != 0) {
        throw std::system_error(errno, std::generic_category(), "deepkv: fsync");
    }
}

uint64_t FileBlockDevice::size() const {
    ensure_open();
    return size_;
}

void FileBlockDevice::close() noexcept {
    if (fd_ < 0) {
        return;
    }
    const int fd = fd_;
    fd_ = -1;
    ::close(fd);
}

void FileBlockDevice::ensure_open() const {
    if (fd_ < 0) {
        throw std::runtime_error("deepkv: device is closed");
    }
}

void FileBlockDevice::preallocate(uint64_t bytes) {
    if (bytes > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) {
        throw std::invalid_argument("deepkv: create_size does not fit in off_t");
    }
    // posix_fallocate returns an error number and does not set errno. Fall back
    // to a sparse file only when the filesystem has no fallocate; ENOSPC and
    // other failures must surface.
    const int rc = ::posix_fallocate(fd_, 0, static_cast<off_t>(bytes));
    if (rc == 0) {
        return;
    }
    if (!fallocate_unsupported(rc)) {
        throw std::system_error(rc, std::generic_category(), "deepkv: posix_fallocate");
    }
    if (::ftruncate(fd_, static_cast<off_t>(bytes)) != 0) {
        throw std::system_error(errno, std::generic_category(), "deepkv: ftruncate");
    }
}

}  // namespace deepkv
