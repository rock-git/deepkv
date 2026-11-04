#include "deepkv/spdk_nvme.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <stdexcept>
#include <vector>

TEST(SpdkNvme, RoundTripOrSkip) {
#if !defined(DEEPKV_WITH_SPDK) || !DEEPKV_WITH_SPDK
    GTEST_SKIP() << "DEEPKV_WITH_SPDK=OFF; file backend is the CI path";
#else
    const char* pci = std::getenv("DEEPKV_SPDK_PCI");
    if (pci == nullptr || pci[0] == '\0') {
        GTEST_SKIP() << "set DEEPKV_SPDK_PCI=0000:01:00.0 to claim a VFIO-bound namespace";
    }
    auto device = deepkv::open_spdk_namespace(pci);
    ASSERT_GT(device->size(), 0u);
    const size_t n = static_cast<size_t>(std::min<uint64_t>(device->size(), 4096));
    std::vector<std::byte> first(n);
    std::vector<std::byte> second(n);
    device->read(0, first.data(), first.size());
    device->write(0, first.data(), first.size());
    device->sync();
    device->read(0, second.data(), second.size());
    EXPECT_EQ(first, second);
    device->close();
    EXPECT_THROW(device->read(0, second.data(), 1), std::runtime_error);
#endif
}
