# deepkv

deepkv is a userspace key-value store for raw NVMe that bypasses the kernel storage stack. Production I/O will be SPDK behind a single `BlockDevice` interface. Phase 0 ships a file-backed stub (`FileBlockDevice`) and a single-threaded append-log engine: `Put` / `Get` / `Erase` write CRC'd records and rebuild an in-memory key index by replaying the log when the engine is opened.

## Build and test

```bash
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Requires CMake 3.20+, Ninja, and a C++20 compiler. GoogleTest is fetched at configure time.

`deepkv` is the static library and `deepkv_shared` is the shared library (both output `libdeepkv`). `-DDEEPKV_ENABLE_SANITIZERS=ON` and `-DDEEPKV_ENABLE_CLANG_TIDY=ON` are reserved for CI.

Values are limited to 1 MiB. The Phase 0 API is synchronous; `flush()` is for crash durability, not for read-after-write visibility.
