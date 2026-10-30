#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/record.hpp"

#include <gtest/gtest.h>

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
    {
        deepkv::FileBlockDevice device(path_, 2ull << 20);
        deepkv::Engine engine(device);
        engine.put("big", value);
        EXPECT_EQ(engine.get("big"), std::optional<std::string>(value));
    }
    deepkv::FileBlockDevice device(path_, 2ull << 20);
    deepkv::Engine engine(device);
    EXPECT_EQ(engine.get("big"), std::optional<std::string>(value));
}

TEST_F(EngineFixture, DeviceFullPreservesEarlierKeys) {
    deepkv::FileBlockDevice device(path_, 64 * 1024);
    deepkv::Engine engine(device);
    engine.put("a", "alpha");
    engine.put("b", "beta");
    const std::string big(32 * 1024, 'x');
    engine.put("c", big);
    EXPECT_THROW(engine.put("d", big), std::runtime_error);
    EXPECT_EQ(engine.get("a"), std::optional<std::string>("alpha"));
    EXPECT_EQ(engine.get("b"), std::optional<std::string>("beta"));
    EXPECT_EQ(engine.get("c"), std::optional<std::string>(big));
}
