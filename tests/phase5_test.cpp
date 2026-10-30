#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/record.hpp"
#include "deepkv/segment.hpp"
#include "deepkv/superblock.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

class TempDir {
 public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "deepkv-p5-XXXXXX").string();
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

uint64_t first_record_end(deepkv::FileBlockDevice& device) {
    std::vector<std::byte> raw(deepkv::kRecordHeaderBytes);
    const uint64_t pos = deepkv::kDataOffset + deepkv::kSegmentHeaderBytes;
    device.read(pos, raw.data(), raw.size());
    const deepkv::RecordHeader header = deepkv::parse_header(raw);
    return pos + deepkv::record_bytes(header.key_len, header.value_len);
}

}  // namespace

TEST(Phase5Test, ValueCacheMatchesDiskUntilPutOrErase) {
    TempDir dir;
    deepkv::Engine::Options options;
    options.segment_size = 64 * 1024;
    options.value_cache_entries = 4;
    const uint64_t bytes = deepkv::kDataOffset + options.segment_size;
    const auto image = dir.path() / "dev.img";
    {
        deepkv::FileBlockDevice device(image, bytes);
        deepkv::Engine engine(device, options);
        engine.put("k", "alpha");
        EXPECT_EQ(engine.get("k"), std::optional<std::string>("alpha"));
        const uint64_t end = first_record_end(device);
        std::byte original{};
        device.read(end - 1, &original, 1);
        const std::byte flipped = original ^ std::byte{0x01};
        device.write(end - 1, &flipped, 1);
        EXPECT_EQ(engine.get("k"), std::optional<std::string>("alpha"));
        device.write(end - 1, &original, 1);
        engine.put("k", "beta");
        EXPECT_EQ(engine.get("k"), std::optional<std::string>("beta"));
        EXPECT_TRUE(engine.erase("k"));
        EXPECT_EQ(engine.get("k"), std::nullopt);
    }
    deepkv::FileBlockDevice device(image, bytes);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get("k"), std::nullopt);
}

TEST(Phase5Test, ScanVisitsEachLiveKeyOnceAcrossReactors) {
    TempDir dir;
    deepkv::Engine::Options options;
    options.segment_size = 64 * 1024;
    options.reactors = 4;
    options.value_cache_entries = 2;
    const uint64_t bytes = static_cast<uint64_t>(options.reactors) * (deepkv::kDataOffset + options.segment_size);
    const auto image = dir.path() / "dev.img";
    std::vector<std::string> live;
    {
        deepkv::FileBlockDevice device(image, bytes);
        deepkv::Engine engine(device, options);
        for (int i = 0; i < 20; ++i) {
            const std::string key = "k" + std::to_string(i);
            engine.put(key, "v" + std::to_string(i));
            if (i % 5 == 0) {
                EXPECT_TRUE(engine.erase(key));
            } else {
                live.push_back(key);
            }
        }
        engine.put("pref-a", "1");
        engine.put("pref-b", "2");
        engine.put("other", "3");
        EXPECT_TRUE(engine.erase("pref-b"));
        const auto prefixed = engine.scan("pref-");
        EXPECT_EQ(prefixed, std::vector<std::string>({"pref-a"}));
        auto all = engine.scan("");
        std::set<std::string> once(all.begin(), all.end());
        EXPECT_EQ(once.size(), all.size());
        EXPECT_EQ(once.count("pref-b"), 0u);
        EXPECT_EQ(once.count("k0"), 0u);
        EXPECT_EQ(once.count("pref-a"), 1u);
        EXPECT_EQ(once.count("other"), 1u);
        for (const auto& key : live) {
            EXPECT_EQ(once.count(key), 1u);
        }
    }
    deepkv::FileBlockDevice device(image, bytes);
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.scan("pref-"), std::vector<std::string>({"pref-a"}));
    EXPECT_EQ(engine.get("pref-a"), std::optional<std::string>("1"));
    EXPECT_EQ(engine.get("k0"), std::nullopt);
}
