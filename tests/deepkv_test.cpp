#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"
#include "deepkv/superblock.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

class TempDir {
 public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "deepkv-XXXXXX").string();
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

class EngineFixture : public ::testing::Test {
 protected:
    void SetUp() override {
        dir_ = std::make_unique<TempDir>();
        path_ = dir_->path() / "dev.img";
    }

    std::unique_ptr<TempDir> dir_;
    std::filesystem::path path_;
    static constexpr uint64_t kDeviceSize = 4ull << 20;
};

}  // namespace

TEST(RecordTest, RoundTripAndDetectsCorruption) {
    std::vector<std::byte> buf(128);
    const std::string value("a\0b", 3);
    deepkv::encode_record(buf, "hello", value, 0);

    deepkv::Record record;
    size_t consumed = 0;
    ASSERT_EQ(deepkv::decode_record(buf, record, consumed), deepkv::DecodeStatus::kOk);
    EXPECT_EQ(consumed, deepkv::record_bytes(5, 3));
    EXPECT_EQ(record.key, "hello");
    EXPECT_EQ(record.value, value);
    EXPECT_EQ(record.flags, 0u);

    buf[deepkv::kRecordHeaderBytes] ^= std::byte{0x01};
    EXPECT_EQ(deepkv::decode_record(buf, record, consumed), deepkv::DecodeStatus::kCorrupt);
}

TEST(RecordTest, ZeroMagicIsEndOfLog) {
    std::vector<std::byte> buf(deepkv::kRecordHeaderBytes);
    deepkv::Record record;
    size_t consumed = 0;
    EXPECT_EQ(deepkv::decode_record(buf, record, consumed), deepkv::DecodeStatus::kEnd);
}

TEST(RecordTest, RejectsOversizedValueAndEmptyKey) {
    std::vector<std::byte> buf(64);
    EXPECT_THROW(deepkv::encode_record(buf, "", "v", 0), std::invalid_argument);
    const std::string huge(static_cast<size_t>(deepkv::kMaxValueSize) + 1, 'x');
    EXPECT_THROW(deepkv::encode_record(std::span<std::byte>{}, "k", huge, 0), std::invalid_argument);
}

TEST(FileBlockDeviceTest, CreateWriteReadAndReopenDoesNotTruncate) {
    TempDir dir;
    const auto path = dir.path() / "disk.img";
    constexpr uint64_t kSize = 64 * 1024;
    std::vector<std::byte> got(4);

    {
        deepkv::FileBlockDevice device(path, kSize);
        EXPECT_EQ(device.size(), kSize);
        const std::byte payload[] = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
        device.write(1, payload, sizeof(payload));
        device.sync();
        device.read(1, got.data(), got.size());
        EXPECT_EQ(got[0], std::byte{1});
        EXPECT_EQ(got[3], std::byte{4});
        EXPECT_THROW(device.read(kSize - 1, got.data(), got.size()), std::out_of_range);
        EXPECT_THROW(device.write(kSize, payload, 1), std::out_of_range);
        device.close();
        EXPECT_THROW(device.read(0, got.data(), 1), std::runtime_error);
    }

    deepkv::FileBlockDevice again(path, kSize * 2);
    EXPECT_EQ(again.size(), kSize);
    again.read(1, got.data(), got.size());
    EXPECT_EQ(got[0], std::byte{1});
    EXPECT_EQ(got[3], std::byte{4});
}

TEST_F(EngineFixture, PutGetOverwriteErase) {
    deepkv::FileBlockDevice device(path_, kDeviceSize);
    deepkv::Engine engine(device);

    engine.put("a", "alpha");
    engine.put("b", "beta");
    engine.put("c", std::string("c\0c", 3));
    engine.put("empty", "");

    EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta"));
    EXPECT_EQ(engine.get("c"), std::optional<std::string>(std::string("c\0c", 3)));
    EXPECT_EQ(engine.get("empty"), std::optional<std::string>(""));
    EXPECT_EQ(engine.get("missing"), std::nullopt);

    engine.put("b", "beta2");
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta2"));
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));

    EXPECT_TRUE(engine.erase("a"));
    EXPECT_FALSE(engine.erase("a"));
    EXPECT_EQ(engine.get("a"), std::nullopt);
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta2"));

    EXPECT_THROW(engine.put("", "x"), std::invalid_argument);
    EXPECT_THROW(engine.put("z", std::string(static_cast<size_t>(deepkv::kMaxValueSize) + 1, 'q')),
                 std::invalid_argument);
}

TEST_F(EngineFixture, RestartReplaysLatestValues) {
    {
        deepkv::FileBlockDevice device(path_, kDeviceSize);
        deepkv::Engine engine(device);
        engine.put("a", "first");
        engine.put("b", "keep");
        engine.put("c", "gone-soon");
        engine.put("a", "second");
        EXPECT_TRUE(engine.erase("c"));
        engine.put("c", "back");
        engine.put("a", "third");
        // No flush(): write completion alone must make the log readable.
    }

    deepkv::FileBlockDevice device(path_, kDeviceSize);
    deepkv::Engine engine(device);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("third"));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("keep"));
    EXPECT_EQ(engine.get("c"), std::optional<std::string>("back"));
    EXPECT_EQ(engine.get("missing"), std::nullopt);

    engine.put("b", "replaced");
    engine.flush();
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("replaced"));
}

TEST_F(EngineFixture, RestartAfterEraseStaysDeleted) {
    {
        deepkv::FileBlockDevice device(path_, kDeviceSize);
        deepkv::Engine engine(device);
        engine.put("a", "alpha");
        engine.put("b", "beta");
        EXPECT_TRUE(engine.erase("a"));
    }
    deepkv::FileBlockDevice device(path_, kDeviceSize);
    deepkv::Engine engine(device);
    EXPECT_EQ(engine.get("a"), std::nullopt);
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta"));
    engine.put("a", "again");
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("again"));
}

TEST_F(EngineFixture, OneMebibyteValueSurvivesRestart) {
    const std::string value(static_cast<size_t>(deepkv::kMaxValueSize), 'm');
    deepkv::Engine::Options options;
    options.segment_size = deepkv::kDefaultSegmentSize;
    const uint64_t device_size = deepkv::kDataOffset + options.segment_size;
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        engine.put("big", value);
        EXPECT_EQ(engine.get("big"), std::optional<std::string>(value));
    }
    deepkv::FileBlockDevice device(path_, device_size);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get("big"), std::optional<std::string>(value));
}

TEST_F(EngineFixture, DeviceFullPreservesEarlierKeys) {
    deepkv::Engine::Options options;
    options.segment_size = 8192;
    deepkv::FileBlockDevice device(path_, deepkv::kDataOffset + options.segment_size);
    deepkv::Engine engine(device, options);
    const std::string big(3000, 'x');
    engine.put("a", big);
    engine.put("b", big);
    EXPECT_THROW(engine.put("c", big), std::runtime_error);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>(big));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>(big));
}

namespace {

struct LocatedRecord {
    uint64_t offset = 0;
    uint32_t length = 0;
    std::string key;
};

std::vector<LocatedRecord> list_records(deepkv::FileBlockDevice& device) {
    const auto superblock = deepkv::read_superblock(device);
    EXPECT_TRUE(superblock.has_value());
    if (!superblock) {
        return {};
    }
    std::vector<LocatedRecord> found;
    const uint64_t segments =
        (device.size() - superblock->data_offset) / superblock->segment_size;
    for (uint64_t id = 0; id < segments; ++id) {
        const uint64_t base = superblock->data_offset + id * superblock->segment_size;
        deepkv::SegmentHeader header;
        const auto state = deepkv::read_segment_header(device, base, header);
        if (state == deepkv::SegmentState::kEmpty) {
            break;
        }
        if (state != deepkv::SegmentState::kValid) {
            break;
        }
        uint64_t pos = base + deepkv::kSegmentHeaderBytes;
        const uint64_t end = base + superblock->segment_size;
        while (pos + deepkv::kRecordHeaderBytes <= end) {
            std::array<std::byte, deepkv::kRecordHeaderBytes> raw{};
            device.read(pos, raw.data(), raw.size());
            const deepkv::RecordHeader record_header = deepkv::parse_header(raw);
            if (record_header.magic == 0) {
                break;
            }
            const size_t total =
                deepkv::record_bytes(record_header.key_len, record_header.value_len);
            std::vector<std::byte> buf(total);
            device.read(pos, buf.data(), buf.size());
            deepkv::Record record;
            size_t consumed = 0;
            if (deepkv::decode_record(buf, record, consumed) != deepkv::DecodeStatus::kOk) {
                break;
            }
            found.push_back(LocatedRecord{pos, static_cast<uint32_t>(total), record.key});
            pos += total;
        }
    }
    return found;
}

void flip_byte(deepkv::FileBlockDevice& device, uint64_t offset) {
    std::byte byte{};
    device.read(offset, &byte, 1);
    byte ^= std::byte{0x01};
    device.write(offset, &byte, 1);
}

}  // namespace

TEST(SuperblockTest, RoundTripAndDetectsCorruption) {
    TempDir dir;
    deepkv::FileBlockDevice device(dir.path() / "disk.img", 64 * 1024);
    deepkv::Superblock superblock;
    superblock.version = deepkv::kSuperblockVersion;
    superblock.segment_size = 4096;
    superblock.data_offset = deepkv::kDataOffset;
    superblock.generation = 1;
    superblock.segments_opened = 0;
    deepkv::write_superblock_slot(device, 0, superblock);

    const deepkv::SlotRead valid = deepkv::read_superblock_slot(device, 0);
    EXPECT_EQ(valid.state, deepkv::SlotState::kValid);
    EXPECT_EQ(valid.superblock.segment_size, 4096u);
    EXPECT_EQ(valid.superblock.generation, 1u);
    EXPECT_EQ(deepkv::read_superblock_slot(device, 1).state, deepkv::SlotState::kBlank);

    flip_byte(device, 16);
    EXPECT_EQ(deepkv::read_superblock_slot(device, 0).state, deepkv::SlotState::kInvalid);
}

TEST(SegmentTest, RoundTripAndDetectsCorruption) {
    TempDir dir;
    deepkv::FileBlockDevice device(dir.path() / "disk.img", 64 * 1024);
    deepkv::write_segment_header(device, 128, 7);
    deepkv::SegmentHeader header;
    EXPECT_EQ(deepkv::read_segment_header(device, 128, header), deepkv::SegmentState::kValid);
    EXPECT_EQ(header.segment_id, 7u);
    flip_byte(device, 128 + 8);
    EXPECT_EQ(deepkv::read_segment_header(device, 128, header), deepkv::SegmentState::kInvalid);
}

TEST_F(EngineFixture, SegmentRollSurvivesRestart) {
    deepkv::Engine::Options options;
    options.segment_size = 4096;
    const uint64_t device_size = deepkv::kDataOffset + 2 * options.segment_size;
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        for (int i = 0; i < 4; ++i) {
            engine.put(std::to_string(i), std::string(1000, static_cast<char>('a' + i)));
        }
    }
    deepkv::FileBlockDevice device(path_, device_size);
    deepkv::Engine engine(device, options);
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(engine.get(std::to_string(i)),
                  std::optional<std::string>(std::string(1000, static_cast<char>('a' + i))));
    }
}

TEST_F(EngineFixture, RecordLargerThanSegmentIsRejected) {
    deepkv::Engine::Options options;
    options.segment_size = 4096;
    deepkv::FileBlockDevice device(path_, deepkv::kDataOffset + options.segment_size);
    deepkv::Engine engine(device, options);
    engine.put("a", "ok");
    EXPECT_THROW(engine.put("b", std::string(5000, 'x')), std::invalid_argument);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("ok"));
}

TEST_F(EngineFixture, TornTailIsDiscardedAndWritable) {
    deepkv::Engine::Options options;
    options.segment_size = 64 * 1024;
    const uint64_t device_size = deepkv::kDataOffset + options.segment_size;
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        engine.put("a", "alpha");
        engine.put("b", "beta-long");
    }
    {
        deepkv::FileBlockDevice device(path_, device_size);
        const auto records = list_records(device);
        ASSERT_EQ(records.size(), 2u);
        ASSERT_EQ(records.back().key, "b");
        flip_byte(device, records.back().offset + records.back().length - 1);
    }
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));
        EXPECT_EQ(engine.get("b"), std::nullopt);
        engine.put("b", "b");
        EXPECT_EQ(engine.get("b"), std::optional<std::string>("b"));
    }
    deepkv::FileBlockDevice device(path_, device_size);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("b"));
}

TEST_F(EngineFixture, CorruptMiddleRecordFailsOpen) {
    deepkv::Engine::Options options;
    options.segment_size = 64 * 1024;
    const uint64_t device_size = deepkv::kDataOffset + options.segment_size;
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        engine.put("a", "alpha");
        engine.put("b", "beta");
    }
    {
        deepkv::FileBlockDevice device(path_, device_size);
        const auto records = list_records(device);
        ASSERT_EQ(records.size(), 2u);
        flip_byte(device, records.front().offset + records.front().length - 1);
    }
    deepkv::FileBlockDevice device(path_, device_size);
    EXPECT_THROW(deepkv::Engine engine(device, options), std::runtime_error);
}

TEST_F(EngineFixture, CorruptNewerSuperblockFallsBack) {
    deepkv::Engine::Options options;
    options.segment_size = 64 * 1024;
    const uint64_t device_size = deepkv::kDataOffset + options.segment_size;
    {
        deepkv::FileBlockDevice device(path_, device_size);
        deepkv::Engine engine(device, options);
        engine.put("a", "alpha");
        engine.put("b", "beta");
    }
    {
        deepkv::FileBlockDevice device(path_, device_size);
        const deepkv::SlotRead older = deepkv::read_superblock_slot(device, 0);
        const deepkv::SlotRead newer = deepkv::read_superblock_slot(device, 1);
        ASSERT_EQ(older.state, deepkv::SlotState::kValid);
        ASSERT_EQ(newer.state, deepkv::SlotState::kValid);
        ASSERT_GT(newer.superblock.generation, older.superblock.generation);
        flip_byte(device, deepkv::kSuperblockSlotBytes + 16);
    }
    deepkv::FileBlockDevice device(path_, device_size);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta"));
    const auto recovered = deepkv::read_superblock(device);
    ASSERT_TRUE(recovered.has_value());
    EXPECT_EQ(recovered->generation, 1u);
}

TEST_F(EngineFixture, IndexKeepsLatestPutAndDeleteAcrossRestart) {
    constexpr int kKeys = 64;
    auto key_of = [](int i) { return "k" + std::to_string(i); };
    auto expect = [](int i) -> std::optional<std::string> {
        if (i % 3 == 0) {
            return std::nullopt;
        }
        if (i % 2 == 0) {
            return "v1-" + std::to_string(i);
        }
        return "v0-" + std::to_string(i);
    };

    {
        deepkv::FileBlockDevice device(path_, kDeviceSize);
        deepkv::Engine engine(device);
        for (int i = 0; i < kKeys; ++i) {
            engine.put(key_of(i), "v0-" + std::to_string(i));
        }
        for (int i = 0; i < kKeys; i += 2) {
            engine.put(key_of(i), "v1-" + std::to_string(i));
        }
        for (int i = 0; i < kKeys; i += 3) {
            EXPECT_TRUE(engine.erase(key_of(i)));
        }
        EXPECT_FALSE(engine.del("missing"));
        for (int i = 0; i < kKeys; ++i) {
            EXPECT_EQ(engine.get(key_of(i)), expect(i));
        }
    }

    {
        deepkv::FileBlockDevice device(path_, kDeviceSize);
        deepkv::Engine engine(device);
        for (int i = 0; i < kKeys; ++i) {
            EXPECT_EQ(engine.get(key_of(i)), expect(i));
        }
        EXPECT_TRUE(engine.del(key_of(1)));
        EXPECT_FALSE(engine.erase(key_of(1)));
        EXPECT_EQ(engine.get(key_of(1)), std::nullopt);
        engine.put(key_of(0), "back");
        EXPECT_EQ(engine.get(key_of(0)), std::optional<std::string>("back"));
    }

    deepkv::FileBlockDevice device(path_, kDeviceSize);
    deepkv::Engine engine(device);
    EXPECT_EQ(engine.get(key_of(0)), std::optional<std::string>("back"));
    EXPECT_EQ(engine.get(key_of(1)), std::nullopt);
    EXPECT_EQ(engine.get(key_of(2)), std::optional<std::string>("v1-2"));
    EXPECT_EQ(engine.get(key_of(4)), std::optional<std::string>("v1-4"));
    EXPECT_EQ(engine.get(key_of(5)), std::optional<std::string>("v0-5"));
}
