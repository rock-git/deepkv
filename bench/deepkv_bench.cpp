#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"
#include "deepkv/superblock.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

struct Args {
    uint64_t records = 100000;
    uint64_t ops = 100000;
    uint64_t value_bytes = 128;
    std::filesystem::path path;
};

void usage(std::ostream& out) {
    out << "usage: deepkv_bench [--records N] [--ops N] [--value-bytes N] [--path FILE]\n"
        << "  Load N keys, then run N operations split 50/50 between read and update.\n";
}

bool parse_u64(const char* text, uint64_t& out) {
    if (text == nullptr || text[0] == '\0') {
        return false;
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    out = static_cast<uint64_t>(value);
    return true;
}

bool parse_args(int argc, char** argv, Args& args, bool& help) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        auto take = [&](uint64_t& dest) {
            if (i + 1 >= argc || !parse_u64(argv[++i], dest)) {
                std::cerr << flag << " needs a non-negative integer\n";
                return false;
            }
            return true;
        };
        if (flag == "--help" || flag == "-h") {
            help = true;
            usage(std::cout);
            return false;
        }
        if (flag == "--records") {
            if (!take(args.records)) {
                return false;
            }
        } else if (flag == "--ops") {
            if (!take(args.ops)) {
                return false;
            }
        } else if (flag == "--value-bytes") {
            if (!take(args.value_bytes)) {
                return false;
            }
        } else if (flag == "--path") {
            if (i + 1 >= argc) {
                std::cerr << "--path needs a file path\n";
                return false;
            }
            args.path = argv[++i];
        } else {
            std::cerr << "unknown argument: " << flag << "\n";
            usage(std::cerr);
            return false;
        }
    }
    if (args.records == 0 || args.ops == 0) {
        std::cerr << "--records and --ops must be > 0\n";
        return false;
    }
    if (args.value_bytes > deepkv::kMaxValueSize) {
        std::cerr << "--value-bytes exceeds 1 MiB\n";
        return false;
    }
    return true;
}

std::string make_key(uint64_t id) {
    std::string key(16, '0');
    key[0] = 'k';
    for (int i = 15; i >= 1; --i) {
        key[static_cast<size_t>(i)] = static_cast<char>('0' + static_cast<int>(id % 10));
        id /= 10;
    }
    return key;
}

std::string make_value(uint64_t id, uint64_t version, uint64_t size) {
    std::string value(static_cast<size_t>(size), static_cast<char>(version & 0xffu));
    for (size_t i = 0; i < value.size() && i < 8; ++i) {
        value[i] = static_cast<char>((id >> (8 * i)) & 0xffu);
    }
    return value;
}

class TempDir {
 public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "deepkv-bench-XXXXXX").string();
        if (::mkdtemp(tmpl.data()) == nullptr) {
            throw std::runtime_error("mkdtemp failed");
        }
        path_ = std::move(tmpl);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
    std::filesystem::path path_;
};

uint64_t device_bytes(uint64_t records, uint64_t ops, uint64_t value_bytes) {
    constexpr uint64_t kKeyLen = 16;
    const uint64_t record = deepkv::record_bytes(kKeyLen, static_cast<size_t>(value_bytes));
    const uint64_t appends = records + ops / 2 + 8;
    if (record != 0 && appends > UINT64_MAX / record) {
        throw std::runtime_error("workload does not fit in a device size");
    }
    const uint64_t payload = record * appends;
    uint64_t segment = deepkv::kDefaultSegmentSize;
    const uint64_t min_segment = deepkv::kSegmentHeaderBytes + record;
    if (segment < min_segment) {
        segment = min_segment;
    }
    const uint64_t usable = segment - deepkv::kSegmentHeaderBytes;
    const uint64_t segments = payload == 0 ? 1 : (payload + usable - 1) / usable;
    return deepkv::kDataOffset + segments * segment;
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    const auto elapsed = std::chrono::steady_clock::now() - start;
    return std::chrono::duration<double>(elapsed).count();
}

void report(const char* phase, uint64_t count, double seconds) {
    const double safe = seconds > 0.0 ? seconds : 1e-9;
    std::cout << phase << " ops=" << count << " seconds=" << seconds << " ops_per_sec=" << (static_cast<double>(count) / safe)
              << '\n';
}

}  // namespace

int main(int argc, char** argv) {
    Args args;
    bool help = false;
    if (!parse_args(argc, argv, args, help)) {
        return help ? 0 : 2;
    }

    try {
        std::unique_ptr<TempDir> temp;
        std::filesystem::path image = args.path;
        if (image.empty()) {
            temp = std::make_unique<TempDir>();
            image = temp->path() / "dev.img";
        }
        const uint64_t bytes = device_bytes(args.records, args.ops, args.value_bytes);
        deepkv::Engine::Options options;
        options.segment_size = deepkv::kDefaultSegmentSize;
        const uint64_t record = deepkv::record_bytes(16, static_cast<size_t>(args.value_bytes));
        if (options.segment_size < deepkv::kSegmentHeaderBytes + record) {
            options.segment_size = deepkv::kSegmentHeaderBytes + record;
        }

        deepkv::FileBlockDevice device(image, bytes);
        deepkv::Engine engine(device, options);

        std::string value = make_value(0, 0, args.value_bytes);
        const auto load_start = std::chrono::steady_clock::now();
        for (uint64_t id = 0; id < args.records; ++id) {
            if (args.value_bytes >= 8) {
                value = make_value(id, 0, args.value_bytes);
            }
            engine.put(make_key(id), value);
        }
        const double load_seconds = seconds_since(load_start);
        report("load", args.records, load_seconds);

        const auto run_start = std::chrono::steady_clock::now();
        for (uint64_t op = 0; op < args.ops; ++op) {
            const uint64_t id = op % args.records;
            const std::string key = make_key(id);
            if ((op & 1u) == 0) {
                if (!engine.get(key)) {
                    std::cerr << "missing key during read: " << key << '\n';
                    return 1;
                }
            } else {
                engine.put(key, make_value(id, 1, args.value_bytes));
            }
        }
        report("run read/update 50/50", args.ops, seconds_since(run_start));
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    return 0;
}
