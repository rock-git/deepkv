#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"
#include "deepkv/superblock.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

class TempDir {
 public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "deepkv-gc-XXXXXX").string();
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

std::string key_at(int i) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "k%03d", i);
    return buf;
}

void flip_byte(deepkv::FileBlockDevice& device, uint64_t offset) {
    std::byte byte{};
    device.read(offset, &byte, 1);
    byte ^= std::byte{0x01};
    device.write(offset, &byte, 1);
}

struct Located {
    uint64_t offset = 0;
    uint32_t length = 0;
    std::string key;
};

std::vector<Located> list_records(deepkv::FileBlockDevice& device, uint64_t segment_size) {
    std::vector<Located> found;
    const uint64_t slots = (device.size() - deepkv::kDataOffset) / segment_size;
    for (uint64_t slot = 0; slot < slots; ++slot) {
        const uint64_t base = deepkv::kDataOffset + slot * segment_size;
        deepkv::SegmentHeader header;
        if (deepkv::read_segment_header(device, base, header) != deepkv::SegmentState::kValid) {
            continue;
        }
        uint64_t pos = base + deepkv::kSegmentHeaderBytes;
        const uint64_t end = base + segment_size;
        while (pos + deepkv::kRecordHeaderBytes <= end) {
            std::vector<std::byte> raw(deepkv::kRecordHeaderBytes);
            device.read(pos, raw.data(), raw.size());
            const deepkv::RecordHeader record_header = deepkv::parse_header(raw);
            if (record_header.magic == 0) {
                break;
            }
            const std::size_t total = deepkv::record_bytes(record_header.key_len, record_header.value_len);
            std::vector<std::byte> buf(total);
            device.read(pos, buf.data(), buf.size());
            deepkv::Record record;
            std::size_t consumed = 0;
            if (deepkv::decode_record(buf, record, consumed) != deepkv::DecodeStatus::kOk) {
                break;
            }
            found.push_back(Located{pos, static_cast<uint32_t>(total), record.key});
            pos += total;
        }
    }
    return found;
}

}  // namespace

TEST(GcTest, RewriteDropsColdSegmentAndReopenKeepsLiveKeys) {
    TempDir dir;
    constexpr uint64_t kSegment = 4096;
    constexpr uint64_t kValue = 400;
    const uint64_t payload = kSegment - deepkv::kSegmentHeaderBytes;
    const int per_segment = static_cast<int>(payload / deepkv::record_bytes(key_at(0).size(), kValue));
    ASSERT_GE(per_segment, 2);
    deepkv::Engine::Options options;
    options.segment_size = kSegment;
    options.gc_live_percent = 100;
    const uint64_t device_bytes = deepkv::kDataOffset + 3 * kSegment;
    const auto image = dir.path() / "dev.img";

    {
        deepkv::FileBlockDevice device(image, device_bytes);
        deepkv::Engine engine(device, options);
        for (int i = 0; i < per_segment; ++i) {
            engine.put(key_at(i), std::string(kValue, 'a'));
        }
        engine.put(key_at(per_segment), std::string(kValue, 'b'));
        engine.put(key_at(0), std::string(kValue, 'c'));
        deepkv::SegmentHeader header;
        EXPECT_EQ(deepkv::read_segment_header(device, deepkv::kDataOffset, header), deepkv::SegmentState::kEmpty);
        for (int i = 1; i < per_segment; ++i) {
            engine.put(key_at(i), std::string(kValue, 'c'));
        }
        for (int i = 0; i <= per_segment; ++i) {
            const char fill = i == per_segment ? 'b' : 'c';
            EXPECT_EQ(engine.get(key_at(i)), std::optional<std::string>(std::string(kValue, fill)));
        }
    }

    deepkv::FileBlockDevice device(image, device_bytes);
    deepkv::Engine engine(device, options);
    for (int i = 0; i <= per_segment; ++i) {
        const char fill = i == per_segment ? 'b' : 'c';
        EXPECT_EQ(engine.get(key_at(i)), std::optional<std::string>(std::string(kValue, fill)));
    }
    engine.put("fresh", "yes");
    EXPECT_EQ(engine.get("fresh"), std::optional<std::string>("yes"));
}

TEST(GcTest, CheckpointReopenMatchesAndTornTailIsDropped) {
    TempDir dir;
    constexpr uint64_t kSegment = 4096;
    constexpr uint64_t kValue = 300;
    const int per_segment =
        static_cast<int>((kSegment - deepkv::kSegmentHeaderBytes) / deepkv::record_bytes(key_at(0).size(), kValue));
    ASSERT_GE(per_segment, 2);
    deepkv::Engine::Options options;
    options.segment_size = kSegment;
    const uint64_t device_bytes = deepkv::kDataOffset + 2 * kSegment;
    const auto image = dir.path() / "dev.img";
    const int total = per_segment + 2;

    {
        deepkv::FileBlockDevice device(image, device_bytes);
        deepkv::Engine engine(device, options);
        for (int i = 0; i < total; ++i) {
            engine.put(key_at(i), "v" + std::to_string(i));
        }
        engine.flush();
    }

    {
        deepkv::FileBlockDevice device(image, device_bytes);
        deepkv::Engine engine(device, options);
        for (int i = 0; i < total; ++i) {
            EXPECT_EQ(engine.get(key_at(i)), std::optional<std::string>("v" + std::to_string(i)));
        }
    }

    std::string torn_key;
    {
        deepkv::FileBlockDevice device(image, device_bytes);
        const auto records = list_records(device, kSegment);
        ASSERT_GE(records.size(), 2u);
        torn_key = records.back().key;
        flip_byte(device, records.back().offset + records.back().length - 1);
    }

    deepkv::FileBlockDevice device(image, device_bytes);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get(torn_key), std::nullopt);
    int survivors = 0;
    for (int i = 0; i < total; ++i) {
        if (key_at(i) == torn_key) {
            continue;
        }
        EXPECT_EQ(engine.get(key_at(i)), std::optional<std::string>("v" + std::to_string(i)));
        ++survivors;
    }
    EXPECT_GT(survivors, 0);
}
