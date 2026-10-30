#include "deepkv/engine.hpp"
#include "deepkv/file_block_device.hpp"
#include "deepkv/file_io_queue.hpp"
#include "deepkv/superblock.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

class TempDir {
 public:
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "deepkv-reactor-XXXXXX").string();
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

deepkv::Engine::Options sharded_options() {
    deepkv::Engine::Options options;
    options.segment_size = 256 * 1024;
    options.reactors = 4;
    return options;
}

uint64_t sharded_device_bytes(const deepkv::Engine::Options& options) {
    return static_cast<uint64_t>(options.reactors) * (deepkv::kDataOffset + options.segment_size);
}

void wait_for_peers(std::atomic<int>& arrived, int threads) {
    arrived.fetch_add(1);
    while (arrived.load() < threads) {
        std::this_thread::yield();
    }
}

}  // namespace

TEST(FileIoQueueTest, SubmitThenPollCompletesInline) {
    TempDir dir;
    deepkv::FileBlockDevice device(dir.path() / "disk.img", 64 * 1024);
    deepkv::FileIoQueue queue(device);
    const std::byte wrote[] = {std::byte{9}, std::byte{8}, std::byte{7}};
    const uint64_t write_id = queue.submit_write(4, wrote, sizeof(wrote));
    const auto write_done = queue.poll();
    ASSERT_TRUE(write_done.has_value());
    EXPECT_EQ(write_done->id, write_id);
    EXPECT_EQ(write_done->status, 0);
    EXPECT_FALSE(queue.poll().has_value());

    std::byte read[3] = {};
    const uint64_t read_id = queue.submit_read(4, read, sizeof(read));
    const auto read_done = queue.poll();
    ASSERT_TRUE(read_done.has_value());
    EXPECT_EQ(read_done->id, read_id);
    EXPECT_EQ(read[0], std::byte{9});
    EXPECT_EQ(read[2], std::byte{7});
}

TEST(ReactorTest, ConcurrentKeysSurviveReplay) {
    TempDir dir;
    const auto options = sharded_options();
    const auto image = dir.path() / "dev.img";
    constexpr int kThreads = 8;
    constexpr int kKeysPerThread = 40;

    {
        deepkv::FileBlockDevice device(image, sharded_device_bytes(options));
        deepkv::Engine engine(device, options);
        std::atomic<int> arrived{0};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                wait_for_peers(arrived, kThreads);
                for (int i = 0; i < kKeysPerThread; ++i) {
                    const std::string key = "t" + std::to_string(t) + "-" + std::to_string(i);
                    engine.put(key, "v-" + key);
                    if (i % 5 == 0) {
                        EXPECT_TRUE(engine.erase(key));
                    }
                }
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
        for (int t = 0; t < kThreads; ++t) {
            for (int i = 0; i < kKeysPerThread; ++i) {
                const std::string key = "t" + std::to_string(t) + "-" + std::to_string(i);
                if (i % 5 == 0) {
                    EXPECT_EQ(engine.get(key), std::nullopt);
                } else {
                    EXPECT_EQ(engine.get(key), std::optional<std::string>("v-" + key));
                }
            }
        }
    }

    deepkv::FileBlockDevice device(image, sharded_device_bytes(options));
    deepkv::Engine engine(device, options);
    for (int t = 0; t < kThreads; ++t) {
        for (int i = 0; i < kKeysPerThread; ++i) {
            const std::string key = "t" + std::to_string(t) + "-" + std::to_string(i);
            if (i % 5 == 0) {
                EXPECT_EQ(engine.get(key), std::nullopt);
                EXPECT_FALSE(engine.del(key));
            } else {
                EXPECT_EQ(engine.get(key), std::optional<std::string>("v-" + key));
            }
        }
    }
}

TEST(ReactorTest, SameKeyOpsStayWholeUnderContention) {
    TempDir dir;
    const auto options = sharded_options();
    const auto image = dir.path() / "dev.img";
    constexpr int kThreads = 4;
    constexpr int kPuts = 50;

    {
        deepkv::FileBlockDevice device(image, sharded_device_bytes(options));
        deepkv::Engine engine(device, options);
        std::atomic<int> arrived{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                wait_for_peers(arrived, kThreads);
                for (int i = 0; i < kPuts; ++i) {
                    const std::string value = "t" + std::to_string(t) + "-" + std::to_string(i);
                    engine.put("hot", value);
                    const auto seen = engine.get("hot");
                    EXPECT_TRUE(seen.has_value());
                    if (seen) {
                        EXPECT_EQ(seen->front(), 't');
                        EXPECT_NE(seen->find('-'), std::string::npos);
                    }
                }
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
        const auto seen = engine.get("hot");
        ASSERT_TRUE(seen.has_value());
        EXPECT_EQ(seen->front(), 't');
        engine.put("hot", "final");
        EXPECT_EQ(engine.get("hot"), std::optional<std::string>("final"));
    }

    deepkv::FileBlockDevice device(image, sharded_device_bytes(options));
    deepkv::Engine engine(device, options);
    EXPECT_EQ(engine.get("hot"), std::optional<std::string>("final"));
    EXPECT_TRUE(engine.erase("hot"));
    EXPECT_EQ(engine.get("hot"), std::nullopt);
    EXPECT_FALSE(engine.del("hot"));
}
