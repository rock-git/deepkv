#include "deepkv/spdk_nvme.hpp"

#include "deepkv/io_queue.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#if defined(DEEPKV_WITH_SPDK) && DEEPKV_WITH_SPDK

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wpedantic"
#pragma clang diagnostic ignored "-Wold-style-cast"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
extern "C" {
#include <spdk/env.h>
#include <spdk/nvme.h>
}
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace deepkv {
namespace {

template <typename Opts>
auto init_env_opts(Opts* opts, int) -> decltype(spdk_env_opts_init(opts, sizeof(*opts)), void()) {
    spdk_env_opts_init(opts, sizeof(*opts));
}

template <typename Opts>
auto init_env_opts(Opts* opts, long) -> decltype(spdk_env_opts_init(opts), void()) {
    spdk_env_opts_init(opts);
}

struct EnvHold {
    static void acquire() {
        std::lock_guard lock(mu());
        if (refs()++ == 0) {
            spdk_env_opts opts{};
            init_env_opts(&opts, 0);
            opts.name = "deepkv";
            opts.shm_id = -1;
            if (spdk_env_init(&opts) < 0) {
                --refs();
                throw std::runtime_error(
                    "deepkv: spdk_env_init failed (hugepages and VFIO must be set up first)");
            }
        }
    }

    static void release() noexcept {
        std::lock_guard lock(mu());
        if (refs() == 0) {
            return;
        }
        if (--refs() == 0) {
            spdk_env_fini();
        }
    }

 private:
    static int& refs() {
        static int n = 0;
        return n;
    }
    static std::mutex& mu() {
        static std::mutex m;
        return m;
    }
};

struct Wait {
    bool done = false;
    int status = 0;
};

void cmd_done(void* arg, const struct spdk_nvme_cpl* cpl) {
    auto* wait = static_cast<Wait*>(arg);
    wait->status = spdk_nvme_cpl_is_error(cpl) ? EIO : 0;
    wait->done = true;
}

struct DmaBuf {
    void* ptr = nullptr;
    explicit DmaBuf(size_t bytes) : ptr(spdk_dma_malloc(bytes, 4096, nullptr)) {
        if (ptr == nullptr) {
            throw std::bad_alloc();
        }
    }
    ~DmaBuf() {
        if (ptr != nullptr) {
            spdk_dma_free(ptr);
        }
    }
    DmaBuf(const DmaBuf&) = delete;
    DmaBuf& operator=(const DmaBuf&) = delete;
};

struct Ctrl {
    spdk_nvme_ctrlr* ctrlr = nullptr;
    spdk_nvme_ns* ns = nullptr;
    uint32_t sector = 0;
    uint32_t max_xfer = 0;
    uint64_t nbytes = 0;
    bool closed = false;

    Ctrl() { EnvHold::acquire(); }
    ~Ctrl() {
        if (ctrlr != nullptr) {
            spdk_nvme_detach(ctrlr);
            ctrlr = nullptr;
        }
        EnvHold::release();
    }
    Ctrl(const Ctrl&) = delete;
    Ctrl& operator=(const Ctrl&) = delete;

    void exec(bool is_write, uint64_t lba, uint32_t lbas, void* dma, spdk_nvme_qpair* qpair) const {
        if (closed) {
            throw std::runtime_error("deepkv: SPDK device is closed");
        }
        Wait wait;
        const int rc = is_write ? spdk_nvme_ns_cmd_write(ns, qpair, dma, lba, lbas, cmd_done, &wait, 0)
                                : spdk_nvme_ns_cmd_read(ns, qpair, dma, lba, lbas, cmd_done, &wait, 0);
        if (rc != 0) {
            throw std::system_error(-rc > 0 ? -rc : EIO, std::generic_category(), "deepkv: NVMe submit");
        }
        while (!wait.done) {
            if (spdk_nvme_qpair_process_completions(qpair, 0) < 0) {
                throw std::runtime_error("deepkv: NVMe qpair completion error");
            }
        }
        if (wait.status != 0) {
            throw std::system_error(wait.status, std::generic_category(), "deepkv: NVMe command failed");
        }
    }
};

class SpdkQueue final : public IoQueue {
 public:
    SpdkQueue(std::shared_ptr<Ctrl> ctrl, uint64_t byte_base, uint64_t byte_length)
        : ctrl_(std::move(ctrl)), base_(byte_base), length_(byte_length) {
        qpair_ = spdk_nvme_ctrlr_alloc_io_qpair(ctrl_->ctrlr, nullptr, 0);
        if (qpair_ == nullptr) {
            throw std::runtime_error("deepkv: failed to allocate an NVMe qpair");
        }
    }

    ~SpdkQueue() override {
        if (qpair_ != nullptr) {
            spdk_nvme_ctrlr_free_io_qpair(qpair_);
        }
    }

    uint64_t submit_read(uint64_t offset, void* buf, size_t length) override {
        check(offset, length);
        transfer(false, base_ + offset, static_cast<std::byte*>(buf), nullptr, length);
        return push(0);
    }

    uint64_t submit_write(uint64_t offset, const void* buf, size_t length) override {
        check(offset, length);
        transfer(true, base_ + offset, nullptr, static_cast<const std::byte*>(buf), length);
        return push(0);
    }

    std::optional<IoCompletion> poll() override {
        if (ready_.empty()) {
            return std::nullopt;
        }
        const IoCompletion done = ready_.front();
        ready_.pop_front();
        return done;
    }

    void sync() override {
        if (ctrl_->closed) {
            throw std::runtime_error("deepkv: SPDK device is closed");
        }
        Wait wait;
        const int rc = spdk_nvme_ns_cmd_flush(ctrl_->ns, qpair_, cmd_done, &wait);
        if (rc != 0) {
            throw std::system_error(-rc > 0 ? -rc : EIO, std::generic_category(), "deepkv: NVMe flush");
        }
        while (!wait.done) {
            if (spdk_nvme_qpair_process_completions(qpair_, 0) < 0) {
                throw std::runtime_error("deepkv: NVMe qpair completion error");
            }
        }
        if (wait.status != 0) {
            throw std::system_error(wait.status, std::generic_category(), "deepkv: NVMe flush failed");
        }
    }

 private:
    void check(uint64_t offset, size_t length) const {
        if (ctrl_->closed) {
            throw std::runtime_error("deepkv: SPDK device is closed");
        }
        if (length == 0) {
            return;
        }
        if (offset > length_ || length > length_ - offset) {
            throw std::out_of_range("deepkv: I/O past end of SPDK queue window");
        }
    }

    uint64_t push(int status) {
        const uint64_t id = next_id_++;
        ready_.push_back(IoCompletion{id, status});
        return id;
    }

    // Translate a byte range into sector I/O. Unaligned edges read-modify-write
    // so the rest of the sector (still inside this window's LBAs) is preserved.
    void transfer(bool is_write, uint64_t abs, std::byte* dst, const std::byte* src, size_t length) {
        const uint32_t sector = ctrl_->sector;
        uint32_t max_bytes = ctrl_->max_xfer;
        if (max_bytes < sector) {
            max_bytes = sector;
        }
        max_bytes = (max_bytes / sector) * sector;
        size_t done = 0;
        while (done < length) {
            const uint64_t cursor = abs + done;
            const uint64_t lba = cursor / sector;
            const uint32_t skip = static_cast<uint32_t>(cursor % sector);
            const uint64_t remaining = length - done;
            uint64_t xfer = ((static_cast<uint64_t>(skip) + remaining + sector - 1) / sector) * sector;
            if (xfer > max_bytes) {
                xfer = max_bytes;
            }
            const uint32_t lbas = static_cast<uint32_t>(xfer / sector);
            if (lba > std::numeric_limits<uint64_t>::max() / 1 ||
                lba + lbas > ctrl_->nbytes / sector) {
                throw std::out_of_range("deepkv: NVMe LBA past end of namespace");
            }
            const uint32_t user_now =
                static_cast<uint32_t>(std::min<uint64_t>(remaining, xfer - skip));
            DmaBuf dma(static_cast<size_t>(xfer));
            const bool partial = skip != 0 || user_now != xfer;
            if (!is_write || partial) {
                ctrl_->exec(false, lba, lbas, dma.ptr, qpair_);
            }
            auto* raw = static_cast<std::byte*>(dma.ptr);
            if (is_write) {
                std::memcpy(raw + skip, src + done, user_now);
                ctrl_->exec(true, lba, lbas, dma.ptr, qpair_);
            } else {
                std::memcpy(dst + done, raw + skip, user_now);
            }
            done += user_now;
        }
    }

    std::shared_ptr<Ctrl> ctrl_;
    spdk_nvme_qpair* qpair_ = nullptr;
    uint64_t base_ = 0;
    uint64_t length_ = 0;
    uint64_t next_id_ = 1;
    std::deque<IoCompletion> ready_;
};

class SpdkBlockDevice final : public BlockDevice, public IoQueueProvider {
 public:
    SpdkBlockDevice(std::string pci_bdf, uint32_t namespace_id) {
        spdk_nvme_transport_id trid{};
        trid.trtype = SPDK_NVME_TRANSPORT_PCIE;
        if (pci_bdf.size() >= sizeof(trid.traddr)) {
            throw std::invalid_argument("deepkv: PCI address is too long");
        }
        std::memcpy(trid.traddr, pci_bdf.data(), pci_bdf.size());

        spdk_nvme_ctrlr_opts opts{};
        spdk_nvme_ctrlr_get_default_ctrlr_opts(&opts, sizeof(opts));
        ctrl_->ctrlr = spdk_nvme_connect(&trid, &opts, sizeof(opts));
        if (ctrl_->ctrlr == nullptr) {
            throw std::runtime_error("deepkv: spdk_nvme_connect failed for " + pci_bdf);
        }
        uint32_t nsid = namespace_id;
        if (nsid == 0) {
            nsid = spdk_nvme_ctrlr_get_first_active_ns(ctrl_->ctrlr);
        }
        ctrl_->ns = spdk_nvme_ctrlr_get_ns(ctrl_->ctrlr, nsid);
        if (ctrl_->ns == nullptr || !spdk_nvme_ns_is_active(ctrl_->ns)) {
            throw std::runtime_error("deepkv: NVMe namespace is not active");
        }
        ctrl_->sector = spdk_nvme_ns_get_sector_size(ctrl_->ns);
        if (ctrl_->sector == 0) {
            throw std::runtime_error("deepkv: NVMe sector size is 0");
        }
        const uint64_t sectors = spdk_nvme_ns_get_num_sectors(ctrl_->ns);
        if (sectors > std::numeric_limits<uint64_t>::max() / ctrl_->sector) {
            throw std::runtime_error("deepkv: NVMe namespace size overflows");
        }
        ctrl_->nbytes = sectors * ctrl_->sector;
        ctrl_->max_xfer = spdk_nvme_ns_get_max_io_xfer_size(ctrl_->ns);
        if (ctrl_->max_xfer == 0) {
            ctrl_->max_xfer = 128 * 1024;
        }
        admin_ = std::make_unique<SpdkQueue>(ctrl_, 0, ctrl_->nbytes);
    }

    ~SpdkBlockDevice() override { close(); }

    void read(uint64_t offset, void* buf, size_t length) const override {
        ensure_open();
        if (length == 0) {
            return;
        }
        const uint64_t id = admin_->submit_read(offset, buf, length);
        wait(*admin_, id);
    }

    void write(uint64_t offset, const void* buf, size_t length) override {
        ensure_open();
        if (length == 0) {
            return;
        }
        const uint64_t id = admin_->submit_write(offset, buf, length);
        wait(*admin_, id);
    }

    void sync() override {
        ensure_open();
        admin_->sync();
    }

    uint64_t size() const override {
        ensure_open();
        return ctrl_->nbytes;
    }

    uint32_t io_alignment() const override { return ctrl_->sector; }

    void close() noexcept override {
        open_ = false;
        if (ctrl_) {
            ctrl_->closed = true;
        }
        admin_.reset();
    }

    std::unique_ptr<IoQueue> open_queue(uint64_t byte_base, uint64_t byte_length) override {
        ensure_open();
        if (byte_length == 0 || byte_base > ctrl_->nbytes || byte_length > ctrl_->nbytes - byte_base) {
            throw std::out_of_range("deepkv: SPDK queue window is outside the namespace");
        }
        return std::make_unique<SpdkQueue>(ctrl_, byte_base, byte_length);
    }

 private:
    static void wait(IoQueue& queue, uint64_t id) {
        for (;;) {
            const auto done = queue.poll();
            if (!done) {
                continue;
            }
            if (done->id != id) {
                throw std::runtime_error("deepkv: unexpected I/O completion");
            }
            if (done->status != 0) {
                throw std::system_error(done->status, std::generic_category(), "deepkv: I/O completion");
            }
            return;
        }
    }

    void ensure_open() const {
        if (!open_ || ctrl_->closed) {
            throw std::runtime_error("deepkv: SPDK device is closed");
        }
    }

    std::shared_ptr<Ctrl> ctrl_ = std::make_shared<Ctrl>();
    mutable std::unique_ptr<SpdkQueue> admin_;
    bool open_ = true;
};

}  // namespace

std::unique_ptr<BlockDevice> open_spdk_namespace(std::string_view pci_bdf, uint32_t namespace_id) {
    if (pci_bdf.empty()) {
        throw std::invalid_argument("deepkv: empty PCI address");
    }
    return std::make_unique<SpdkBlockDevice>(std::string(pci_bdf), namespace_id);
}

}  // namespace deepkv

#else

namespace deepkv {

std::unique_ptr<BlockDevice> open_spdk_namespace(std::string_view pci_bdf, uint32_t namespace_id) {
    (void)pci_bdf;
    (void)namespace_id;
    throw std::runtime_error("deepkv: built without SPDK; reconfigure with -DDEEPKV_WITH_SPDK=ON");
}

}  // namespace deepkv

#endif
