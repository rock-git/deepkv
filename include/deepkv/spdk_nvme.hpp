#pragma once

#include "deepkv/block_device.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace deepkv {

// Open one NVMe namespace as a byte-addressed BlockDevice.
//
// `pci_bdf` is a PCI address such as "0000:01:00.0". `namespace_id` 0 selects
// the first active namespace. The device claims the controller through SPDK
// (VFIO, hugepages). Byte reads and writes are split into LBAs with bounce
// buffers, so LogEngine's record layout does not change.
//
// Pass the device to Engine the same way as FileBlockDevice. Each reactor
// then allocates its own qpair. Requires a build with -DDEEPKV_WITH_SPDK=ON
// and SPDK >= 23.01 (`pkg-config spdk_nvme`).
//
// Throws std::invalid_argument on an empty address and std::runtime_error if
// this binary has no SPDK or the controller cannot be claimed.
[[nodiscard]] std::unique_ptr<BlockDevice> open_spdk_namespace(std::string_view pci_bdf,
                                                              uint32_t namespace_id = 0);

}  // namespace deepkv
