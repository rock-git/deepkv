# deepkv

deepkv is a userspace key-value store for raw NVMe that bypasses the kernel storage stack. Production I/O will be SPDK behind a single `BlockDevice` interface. This tree is still the file-backed stub (`FileBlockDevice`): a single-threaded engine serves `Put` / `Get` / `Erase` from an in-memory key index.

The on-disk image is a dual-slot CRC'd superblock followed by fixed-size append segments of CRC'd records. Opening the engine replays those segments. A torn tail record (bad CRC, with only zeros after it) is dropped and the next `Put` overwrites it; a bad record with committed data after it fails open. `flush()` is for crash durability, not for read-after-write visibility. Values are limited to 1 MiB.

## Build and test

```bash
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Requires CMake 3.20+, Ninja, and a C++20 compiler. GoogleTest is fetched at configure time.

`deepkv` is the static library and `deepkv_shared` is the shared library (both output `libdeepkv`). `-DDEEPKV_ENABLE_SANITIZERS=ON` and `-DDEEPKV_ENABLE_CLANG_TIDY=ON` are reserved for CI. The block API is synchronous.
