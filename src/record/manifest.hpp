#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include "core/error.hpp"
#include "record/format.hpp"

namespace terminal::record {

inline constexpr std::uint32_t kManifestSchemaVersion = 2;

struct TopicEntry {
    std::uint32_t id{0};
    std::string name;
    std::string direction{"down"};
    std::uint32_t qos{0};
};

struct GapEntry {
    std::int64_t t_mono_ns{0};
    std::string kind;
};

struct Manifest {
    std::string session_id;
    std::string node_version;
    std::string client_id;
    std::string protocol_rev;
    std::string started_at;
    std::string state{"recording"};
    std::int64_t started_realtime_ns{0};
    std::int64_t started_mono_ns{0};
    std::int64_t realtime_minus_mono_ns{0};
    std::string up_file{"mqtt_up.pb.zst"};
    std::string down_file{"mqtt_down.pb.zst"};
    std::string video_file; // 延迟至首个带参数集的 IRAP 写入后置为 "video.mkv"
    std::int64_t video_first_frame_mono_ns{0};
    std::uint32_t video_width{0};
    std::uint32_t video_height{0};
    std::uint64_t video_frames{0};
    std::uint64_t video_keyframes{0};
    std::uint64_t video_bytes{0};
    std::uint64_t video_dropped{0};
    std::uint64_t disk_free_mib{0};
    bool disk_warn{false};
    bool disk_stopped{false};
    std::vector<TopicEntry> topics;
    std::vector<GapEntry> gaps;
    std::uint64_t up_records{0};
    std::uint64_t down_records{0};
    std::uint64_t up_dropped{0};
    std::uint64_t down_dropped{0};
    std::uint64_t record_dropped{0};
    std::uint64_t up_bytes{0};
    std::uint64_t down_bytes{0};
};

inline std::string json_escape(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (byte < 0x20) {
                out += "\\u00";
                out.push_back(kHex[(byte >> 4U) & 0x0FU]);
                out.push_back(kHex[byte & 0x0FU]);
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

inline std::string render_manifest(const Manifest& manifest) {
    std::string out;
    out += "{\n";
    out += "  \"schema_version\": " + std::to_string(kManifestSchemaVersion) + ",\n";
    out += "  \"session_id\": \"" + json_escape(manifest.session_id) + "\",\n";
    out += "  \"node_version\": \"" + json_escape(manifest.node_version) + "\",\n";
    out += "  \"client_id\": \"" + json_escape(manifest.client_id) + "\",\n";
    out += "  \"protocol_rev\": \"" + json_escape(manifest.protocol_rev) + "\",\n";
    out += "  \"started_at\": \"" + json_escape(manifest.started_at) + "\",\n";
    out += "  \"started_realtime_ns\": " + std::to_string(manifest.started_realtime_ns) + ",\n";
    out += "  \"started_mono_ns\": " + std::to_string(manifest.started_mono_ns) + ",\n";
    out +=
        "  \"realtime_minus_mono_ns\": " + std::to_string(manifest.realtime_minus_mono_ns) + ",\n";
    out += "  \"state\": \"" + json_escape(manifest.state) + "\",\n";
    out += "  \"files\": {\"up\": \"" + json_escape(manifest.up_file) + "\", \"down\": \""
         + json_escape(manifest.down_file) + "\", \"video\": \"" + json_escape(manifest.video_file)
         + "\", \"record_format_version\": " + std::to_string(kFormatVersion) + "},\n";
    out += "  \"video\": {\"first_frame_mono_ns\": "
         + std::to_string(manifest.video_first_frame_mono_ns)
         + ", \"width\": " + std::to_string(manifest.video_width)
         + ", \"height\": " + std::to_string(manifest.video_height)
         + ", \"frames\": " + std::to_string(manifest.video_frames)
         + ", \"keyframes\": " + std::to_string(manifest.video_keyframes)
         + ", \"bytes\": " + std::to_string(manifest.video_bytes)
         + ", \"dropped\": " + std::to_string(manifest.video_dropped) + "},\n";
    out += "  \"disk\": {\"free_mib\": " + std::to_string(manifest.disk_free_mib)
         + ", \"warn\": " + std::string{manifest.disk_warn ? "true" : "false"}
         + ", \"stopped\": " + std::string{manifest.disk_stopped ? "true" : "false"} + "},\n";
    out += "  \"counters\": {\"up_records\": " + std::to_string(manifest.up_records)
         + ", \"down_records\": " + std::to_string(manifest.down_records)
         + ", \"up_dropped\": " + std::to_string(manifest.up_dropped)
         + ", \"down_dropped\": " + std::to_string(manifest.down_dropped)
         + ", \"record_dropped\": " + std::to_string(manifest.record_dropped)
         + ", \"up_bytes\": " + std::to_string(manifest.up_bytes)
         + ", \"down_bytes\": " + std::to_string(manifest.down_bytes) + "},\n";

    out += "  \"topics\": [";
    for (std::size_t i = 0; i < manifest.topics.size(); ++i) {
        const auto& topic = manifest.topics[i];
        if (i != 0) {
            out += ", ";
        }
        out += "{\"id\": " + std::to_string(topic.id) + ", \"name\": \"" + json_escape(topic.name)
             + "\", \"direction\": \"" + json_escape(topic.direction)
             + "\", \"qos\": " + std::to_string(topic.qos) + "}";
    }
    out += "],\n";

    out += "  \"gaps\": [";
    for (std::size_t i = 0; i < manifest.gaps.size(); ++i) {
        const auto& gap = manifest.gaps[i];
        if (i != 0) {
            out += ", ";
        }
        out += "{\"t_mono_ns\": " + std::to_string(gap.t_mono_ns) + ", \"kind\": \""
             + json_escape(gap.kind) + "\"}";
    }
    out += "]\n";
    out += "}\n";
    return out;
}

struct ManifestWriteResult {
    bool replaced{false};
    core::Error error{};

    [[nodiscard]] bool ok() const noexcept { return error.code == core::ErrorCode::None; }
    explicit operator bool() const noexcept { return ok(); }
};

inline ManifestWriteResult write_manifest(std::string_view path, const Manifest& manifest) {
    if (path.empty()) {
        return {false, core::make_error(core::ErrorCode::InvalidArgument, "manifest path empty")};
    }
    const std::filesystem::path file_path{std::string{path}};
    const auto parent = file_path.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return {
                false, core::make_error(core::ErrorCode::Io, "manifest mkdir failed", ec.value())};
        }
    }

    const std::string text = render_manifest(manifest);
    const std::string temp_path = file_path.string() + ".tmp";
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return {false, core::make_error(core::ErrorCode::Io, "manifest open failed", errno)};
    }

    std::size_t written = 0;
    while (written < text.size()) {
        const auto result = ::write(fd, text.data() + written, text.size() - written);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int saved = errno;
            ::close(fd);
            ::unlink(temp_path.c_str());
            return {false, core::make_error(core::ErrorCode::Io, "manifest write failed", saved)};
        }
        if (result == 0) {
            ::close(fd);
            ::unlink(temp_path.c_str());
            return {false, core::make_error(core::ErrorCode::Io, "manifest write returned zero")};
        }
        written += static_cast<std::size_t>(result);
    }
    if (::fsync(fd) != 0) {
        const int saved = errno;
        ::close(fd);
        ::unlink(temp_path.c_str());
        return {false, core::make_error(core::ErrorCode::Io, "manifest fsync failed", saved)};
    }
    ::close(fd);

    const std::string dir_path = parent.empty() ? std::string{"."} : parent.string();
    const int dir_fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd < 0) {
        const int saved = errno;
        ::unlink(temp_path.c_str());
        return {false, core::make_error(core::ErrorCode::Io, "manifest dir open failed", saved)};
    }

    if (::rename(temp_path.c_str(), file_path.c_str()) != 0) {
        const int saved = errno;
        ::close(dir_fd);
        ::unlink(temp_path.c_str());
        return {false, core::make_error(core::ErrorCode::Io, "manifest rename failed", saved)};
    }

    if (::fsync(dir_fd) != 0) {
        const int saved = errno;
        ::close(dir_fd);
        return {true, core::make_error(core::ErrorCode::Io, "manifest dir fsync failed", saved)};
    }
    ::close(dir_fd);
    return {true, {}};
}

} // namespace terminal::record
