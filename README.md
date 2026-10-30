# deepkv

deepkv is a userspace key-value store for raw NVMe that bypasses the kernel storage stack. Production I/O will be SPDK behind a single `BlockDevice` interface. This tree is still the file-backed stub (`FileBlockDevice`). `Engine` hashes each key onto a reactor thread; that thread owns one shard of the index and one `IoQueue` (a qpair stand-in the file backend completes inline). The default is one reactor, which is a single log over the whole device.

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
