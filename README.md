# deepkv

Project site: <https://rock-git.github.io/deepkv/>

deepkv is a userspace key-value store for raw NVMe that bypasses the kernel storage stack. `Engine` hashes each key onto a reactor thread; that thread owns one shard of the index and one `IoQueue`. The default build uses a file-backed device so CI does not need NVMe, hugepages, or root. `-DDEEPKV_WITH_SPDK=ON` adds an NVMe backend: one qpair per reactor, byte offsets translated to LBAs. The default is one reactor, which is a single log over the whole device.

The on-disk image is a dual-slot CRC'd superblock followed by fixed-size append segments of CRC'd records. Opening the engine replays the open tail; a checkpoint stored beside the superblock skips sealed segments. A torn tail record is still dropped. Segment GC is off unless `gc_live_percent` is set. A per-reactor value cache is off unless `value_cache_entries` is set. `scan(prefix)` returns every live key with that prefix, sorted; an empty prefix visits all live keys. `flush()` is for crash durability, not for read-after-write visibility. Values are limited to 1 MiB.

## Build and test

```bash
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Requires CMake 3.20+, Ninja, and a C++20 compiler. GoogleTest is fetched at configure time.

`deepkv` is the static library and `deepkv_shared` is the shared library (both output `libdeepkv`). `-DDEEPKV_ENABLE_SANITIZERS=ON` and `-DDEEPKV_ENABLE_CLANG_TIDY=ON` are reserved for CI. The block API is synchronous. Delete is `Engine::erase` (`delete` is a keyword); `Engine::del` is the same call.

## Benchmark

`deepkv_bench` is a small YCSB-style subset on the file backend: load N keys, then a 50/50 read/update run. `ctest` runs a 100-record smoke of the same binary.

```bash
cmake --build build --target deepkv_bench
./build/deepkv_bench --records 100000 --ops 100000 --value-bytes 128
```

Optional fio baseline on a file of similar size. That measures the filesystem, not the KV engine:

```bash
fio --name=deepkv-baseline --filename=/tmp/deepkv-fio.img --size=64M \
  --rw=randrw --rwmixread=50 --bs=128 --iodepth=1 --ioengine=psync --direct=0
```

## SPDK NVMe backend

`cmake -B build` does not look for SPDK. File-backend `ctest` does not need hugepages, VFIO, or root.

```bash
export PKG_CONFIG_PATH=/path/to/spdk/lib/pkgconfig
cmake -B build-spdk -G Ninja -DDEEPKV_WITH_SPDK=ON
cmake --build build-spdk
ctest --test-dir build-spdk --output-on-failure
```

SPDK >= 23.01 must provide `pkg-config spdk_nvme`. Without `DEEPKV_SPDK_PCI` the SPDK test skips. A round trip of the first 4 KiB (read back what was written) runs only when that variable is a PCI address such as `0000:01:00.0`.

`open_spdk_namespace("0000:01:00.0")` returns a `BlockDevice`. Pass it to `Engine` as you would a `FileBlockDevice`. Each reactor opens its own qpair on that namespace.

SPDK has to claim the drive from userspace. The kernel `nvme` driver must not be bound to it, and the process needs 2 MiB hugepages:

```bash
echo 512 | sudo tee /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages
sudo modprobe vfio-pci
# from an SPDK checkout; binds every NVMe device it finds unless you limit HUGEMEM / PCI_ALLOWED
sudo PCI_ALLOWED="0000:01:00.0" scripts/setup.sh
```

`scripts/setup.sh` is the supported bind path (VFIO or UIO). Unbind back to the kernel with `scripts/setup.sh reset`. Do not point `DEEPKV_SPDK_PCI` at a disk you cannot overwrite; the optional test rewrites the first 4 KiB with the bytes it just read.
