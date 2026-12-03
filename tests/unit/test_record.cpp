#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <unistd.h>

#include <gtest/gtest.h>

#include "record/manifest.hpp"
#include "record/reader.hpp"
#include "record/recorder.hpp"
#include "record/writer.hpp"

namespace {

namespace record = teleop::record;

class TempDir {
public:
    TempDir() {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path()
              / ("teleop-record-" + std::to_string(::getpid()) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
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

record::Record make_record(
    std::int64_t t_mono_ns, std::uint32_t topic_id, record::Direction direction,
    std::string_view payload) {
    record::Record out;
    out.set_t_mono_ns(t_mono_ns);
    out.set_topic_id(topic_id);
    out.set_direction(direction);
    out.set_payload(std::string{payload});
    out.set_marker(record::MARKER_NONE);
    return out;
}

} // namespace

TEST(Record, WritesAndReadsBack) {
    TempDir temp;
    const auto path = (temp.path() / "mqtt_up.pb.zst").string();

    record::Writer writer{path};
    ASSERT_TRUE(writer.open());
    ASSERT_TRUE(writer.write(make_record(123, 2, record::DIRECTION_UP, "abc")).has_value());
    ASSERT_TRUE(writer.write(make_record(456, 2, record::DIRECTION_UP, "de")).has_value());
    ASSERT_TRUE(writer.flush().has_value());
    ASSERT_TRUE(writer.close().has_value());
    EXPECT_EQ(writer.records(), 2U);

    auto result = record::read_records(path);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->records.size(), 2U);
    EXPECT_FALSE(result->truncated);
    EXPECT_EQ(result->records[0].t_mono_ns(), 123);
    EXPECT_EQ(result->records[0].topic_id(), 2U);
    EXPECT_EQ(result->records[0].direction(), record::DIRECTION_UP);
    EXPECT_EQ(result->records[0].payload(), "abc");
    EXPECT_EQ(result->records[1].payload(), "de");
}

TEST(Record, WritesMarkers) {
    TempDir temp;
    const auto path = (temp.path() / "mqtt_down.pb.zst").string();

    record::Writer writer{path};
    ASSERT_TRUE(writer.open());
    record::Record marker;
    marker.set_t_mono_ns(999);
    marker.set_topic_id(0);
    marker.set_direction(record::DIRECTION_MARKER);
    marker.set_marker(record::MARKER_MQTT_DISCONNECTED);
    marker.set_payload("reason");
    ASSERT_TRUE(writer.write(marker).has_value());
    ASSERT_TRUE(writer.close().has_value());

    auto result = record::read_records(path);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->records.size(), 1U);
    EXPECT_EQ(result->records[0].direction(), record::DIRECTION_MARKER);
    EXPECT_EQ(result->records[0].marker(), record::MARKER_MQTT_DISCONNECTED);
    EXPECT_EQ(result->records[0].payload(), "reason");
}

TEST(Record, ToleratesTruncatedTail) {
    TempDir temp;
    const auto path = (temp.path() / "mqtt_up.pb.zst").string();

    record::Writer writer{path};
    ASSERT_TRUE(writer.open());
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(writer.write(make_record(i, 2, record::DIRECTION_UP, std::string(32, 'x')))
                        .has_value());
    }
    ASSERT_TRUE(writer.close().has_value());

    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    ASSERT_FALSE(ec);
    ASSERT_GT(size, 8U);
    std::filesystem::resize_file(path, size - 8U, ec);
    ASSERT_FALSE(ec);

    auto result = record::read_records(path);
    ASSERT_TRUE(result.has_value()) << teleop::core::error_code_name(result.error().code) << ":"
                                    << std::string{result.error().context};
    EXPECT_TRUE(result->truncated);
    EXPECT_LT(result->records.size(), 20U);
}

TEST(Record, ReadsPastOutputBufferBoundary) {
    TempDir temp;
    const auto path = (temp.path() / "mqtt_up.pb.zst").string();

    record::Writer writer{path};
    ASSERT_TRUE(writer.open());
    for (int i = 0; i < 200; ++i) {
        ASSERT_TRUE(writer.write(make_record(i, 2, record::DIRECTION_UP, std::string(2048, 'x')))
                        .has_value());
    }
    ASSERT_TRUE(writer.close().has_value());

    auto result = record::read_records(path);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->truncated);
    EXPECT_EQ(result->records.size(), 200U);
}

TEST(Record, FinalManifestFailureReportsError) {
    TempDir temp;
    record::Recorder recorder;

    record::RecorderStartConfig config{};
    config.session_root = temp.path().string();
    config.node_version = "test";
    config.client_id = "1";
    config.protocol_rev = "test-rev";
    config.now_mono_ns = 1'000'000'000;
    config.now_realtime_ns = 1'700'000'000'000'000'000;
    config.flush_interval_ms = 20;
    config.manifest_interval_ms = 1000;
    config.queue_capacity = 32;
    config.topics.push_back(record::TopicEntry{2, "CustomControl", "up", 0});

    ASSERT_TRUE(recorder.start(config));
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Active, 3000));
    const auto snapshot = recorder.snapshot();
    ASSERT_FALSE(snapshot.session_dir.empty());
    ASSERT_TRUE(std::filesystem::create_directory(snapshot.session_dir + "/manifest.json.tmp"));

    recorder.stop();
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Error, 3000));
    EXPECT_EQ(recorder.snapshot().error_code, record::RecorderErrorCode::Write);

    recorder.stop();
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Error, 3000));
    EXPECT_EQ(recorder.snapshot().error_code, record::RecorderErrorCode::Write);
}

TEST(Record, PeriodicManifestFailureStopsSession) {
    TempDir temp;
    record::Recorder recorder;

    record::RecorderStartConfig config{};
    config.session_root = temp.path().string();
    config.node_version = "test";
    config.client_id = "1";
    config.protocol_rev = "test-rev";
    config.now_mono_ns = 1'000'000'000;
    config.now_realtime_ns = 1'700'000'000'000'000'000;
    config.flush_interval_ms = 20;
    config.manifest_interval_ms = 1000;
    config.queue_capacity = 32;
    config.topics.push_back(record::TopicEntry{2, "CustomControl", "up", 0});

    ASSERT_TRUE(recorder.start(config));
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Active, 3000));
    const auto snapshot = recorder.snapshot();
    ASSERT_FALSE(snapshot.session_dir.empty());
    ASSERT_TRUE(std::filesystem::create_directory(snapshot.session_dir + "/manifest.json.tmp"));

    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Error, 4000));
    EXPECT_EQ(recorder.snapshot().error_code, record::RecorderErrorCode::Write);
}

TEST(Record, RejectsInvalidHeader) {
    TempDir temp;
    const auto path = temp.path() / "bad.pb.zst";
    {
        std::ofstream out{path, std::ios::binary};
        out << "not-a-record-file";
    }

    auto result = record::read_records(path.string());
    EXPECT_FALSE(result.has_value());
}

TEST(Record, ManifestContainsSchemaAndCounters) {
    record::Manifest manifest{};
    manifest.session_id = "20261201_120000";
    manifest.node_version = "0.1.0";
    manifest.client_id = "103";
    manifest.protocol_rev = "2027-V1.0.0";
    manifest.started_at = "2026-12-01T12:00:00+08:00";
    manifest.started_realtime_ns = 100;
    manifest.started_mono_ns = 10;
    manifest.realtime_minus_mono_ns = 90;
    manifest.state = "recording";
    manifest.up_records = 3;
    manifest.down_records = 4;
    manifest.up_bytes = 30;
    manifest.down_bytes = 40;
    manifest.topics.push_back(record::TopicEntry{2, "CustomControl", "up", 0});
    manifest.gaps.push_back(record::GapEntry{55, "mqtt_disconnected"});

    TempDir temp;
    const auto path = (temp.path() / "manifest.json").string();
    const auto write_result = record::write_manifest(path, manifest);
    ASSERT_TRUE(write_result);
    EXPECT_TRUE(write_result.replaced);

    std::ifstream input{path};
    ASSERT_TRUE(input.good());
    const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};

    EXPECT_NE(text.find("\"schema_version\": 1"), std::string::npos);
    EXPECT_NE(text.find("\"client_id\": \"103\""), std::string::npos);
    EXPECT_NE(text.find("\"up_records\": 3"), std::string::npos);
    EXPECT_NE(text.find("\"CustomControl\""), std::string::npos);
    EXPECT_NE(text.find("\"mqtt_disconnected\""), std::string::npos);
}

TEST(Record, EscapesJsonStrings) {
    const std::string escaped = record::json_escape("a\"b\\c\nd");
    EXPECT_EQ(escaped, "a\\\"b\\\\c\\nd");
}

TEST(Record, RecorderWritesSessionAndFinalizesManifest) {
    TempDir temp;
    record::Recorder recorder;

    record::RecorderStartConfig config{};
    config.session_root = temp.path().string();
    config.node_version = "test";
    config.client_id = "1";
    config.protocol_rev = "test-rev";
    config.now_mono_ns = 1'000'000'000;
    config.now_realtime_ns = 1'700'000'000'000'000'000;
    config.flush_interval_ms = 20;
    config.manifest_interval_ms = 1000;
    config.queue_capacity = 32;
    config.topics.push_back(record::TopicEntry{2, "CustomControl", "up", 0});
    config.topics.push_back(record::TopicEntry{10, "GameStatus", "down", 0});

    ASSERT_TRUE(recorder.start(config));
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Active, 3000))
        << recorder.snapshot().last_error;

    const std::array<std::byte, 2> payload{std::byte{1}, std::byte{2}};
    recorder.enqueue(record::DIRECTION_UP, 2, 100, payload);
    recorder.enqueue(record::DIRECTION_DOWN, 10, 200, payload);
    recorder.marker(record::MARKER_MQTT_DISCONNECTED, 300);

    recorder.stop();
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Inactive, 3000));

    const auto snapshot = recorder.snapshot();
    ASSERT_FALSE(snapshot.session_dir.empty());

    auto up = record::read_records(snapshot.session_dir + "/mqtt_up.pb.zst");
    ASSERT_TRUE(up.has_value());
    ASSERT_EQ(up->records.size(), 3U);
    EXPECT_EQ(up->records[0].direction(), record::DIRECTION_UP);
    EXPECT_EQ(up->records[1].marker(), record::MARKER_MQTT_DISCONNECTED);
    EXPECT_EQ(up->records[2].marker(), record::MARKER_RECORD_STOPPED);

    auto down = record::read_records(snapshot.session_dir + "/mqtt_down.pb.zst");
    ASSERT_TRUE(down.has_value());
    ASSERT_EQ(down->records.size(), 3U);
    EXPECT_EQ(down->records[0].direction(), record::DIRECTION_DOWN);
    EXPECT_EQ(down->records[1].marker(), record::MARKER_MQTT_DISCONNECTED);
    EXPECT_EQ(down->records[2].marker(), record::MARKER_RECORD_STOPPED);

    std::ifstream manifest{snapshot.session_dir + "/manifest.json"};
    ASSERT_TRUE(manifest.good());
    const std::string text{
        std::istreambuf_iterator<char>{manifest}, std::istreambuf_iterator<char>{}};
    EXPECT_NE(text.find("\"state\": \"finalized\""), std::string::npos);
    EXPECT_NE(text.find("\"up_records\": 1"), std::string::npos);
    EXPECT_NE(text.find("\"down_records\": 1"), std::string::npos);

    EXPECT_EQ(recorder.stats().up_records, 1U);
    EXPECT_EQ(recorder.stats().down_records, 1U);
    EXPECT_EQ(recorder.stats().markers, 2U);

    ASSERT_TRUE(recorder.start(config));
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Active, 3000));
    recorder.enqueue(record::DIRECTION_UP, 2, 400, payload);
    recorder.stop();
    ASSERT_TRUE(recorder.wait_for(record::RecorderState::Inactive, 3000));

    const auto second = recorder.snapshot();
    ASSERT_FALSE(second.session_dir.empty());
    EXPECT_NE(second.session_dir, snapshot.session_dir);

    std::ifstream second_manifest{second.session_dir + "/manifest.json"};
    ASSERT_TRUE(second_manifest.good());
    const std::string second_text{
        std::istreambuf_iterator<char>{second_manifest}, std::istreambuf_iterator<char>{}};
    EXPECT_NE(second_text.find("\"up_records\": 1"), std::string::npos);
    EXPECT_NE(second_text.find("\"down_records\": 0"), std::string::npos);
    EXPECT_EQ(recorder.stats().up_records, 2U);
}
