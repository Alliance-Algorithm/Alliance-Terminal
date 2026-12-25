#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/mem.h>
}

#include "core/error.hpp"
#include "video/hevc_nal.hpp"

namespace terminal::record {

// 零重编码 Matroska (HEVC Annex-B -> video.mkv) 封装写入器：
// - 延迟打开：在首个带完整 VPS/SPS/PPS 的 IRAP 到来时再创建文件并写头；
// - 真实单调时间轴：时间基 1/1000 ms，PTS/DTS = (t_mono_ns - session_start_mono_ns) / 1e6；
// - 抗 SIGKILL：短 Cluster + 周期 av_write_frame(nullptr) + avio_flush，强杀后已刷出 Cluster
// 可播可读。
class MkvWriter {
public:
    explicit MkvWriter(std::string path, std::int64_t session_start_mono_ns)
        : path_{std::move(path)}
        , session_start_mono_ns_{session_start_mono_ns} {}

    ~MkvWriter() { (void)close(); }

    MkvWriter(const MkvWriter&) = delete;
    MkvWriter& operator=(const MkvWriter&) = delete;
    MkvWriter(MkvWriter&&) = delete;
    MkvWriter& operator=(MkvWriter&&) = delete;

    core::Result<void> write_frame(
        std::int64_t t_mono_ns, bool is_irap, std::span<const std::byte> annexb,
        std::span<const std::byte> extradata_annexb, std::uint32_t width, std::uint32_t height) {
        if (annexb.empty()) {
            return {};
        }
        if (!open_) {
            if (!is_irap || extradata_annexb.empty()) {
                // 等待首个带参数集的关键帧起录，杜绝片头花屏。
                return {};
            }
            auto open_res = open_muxer(extradata_annexb, width, height);
            if (!open_res) {
                return open_res;
            }
            first_frame_mono_ns_ = t_mono_ns;
            last_flush_mono_ns_ = t_mono_ns;
        }

        const std::int64_t rel_ns = std::max<std::int64_t>(0, t_mono_ns - session_start_mono_ns_);
        std::int64_t pts_ms = rel_ns / 1'000'000LL;
        if (has_last_pts_ && pts_ms <= last_pts_ms_) {
            pts_ms = last_pts_ms_ + 1;
        }
        last_pts_ms_ = pts_ms;
        has_last_pts_ = true;

        AVPacket* pkt = av_packet_alloc();
        if (pkt == nullptr) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "av_packet_alloc failed"));
        }
        if (av_new_packet(pkt, static_cast<int>(annexb.size())) < 0) {
            av_packet_free(&pkt);
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "av_new_packet failed"));
        }
        std::memcpy(pkt->data, annexb.data(), annexb.size());
        pkt->stream_index = stream_->index;
        pkt->pts = pts_ms;
        pkt->dts = pts_ms;
        if (is_irap) {
            pkt->flags |= AV_PKT_FLAG_KEY;
        }

        // 若到达新关键帧且距上次刷盘已超过 500 ms，先切 Cluster 再写关键帧，抗 SIGKILL。
        if (is_irap && frames_ > 0 && (t_mono_ns - last_flush_mono_ns_) >= 500'000'000LL) {
            (void)av_write_frame(fmt_ctx_, nullptr);
            avio_flush(fmt_ctx_->pb);
            last_flush_mono_ns_ = t_mono_ns;
        }

        const int rc = av_write_frame(fmt_ctx_, pkt);
        av_packet_free(&pkt);
        if (rc < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv av_write_frame failed", -rc));
        }

        ++frames_;
        if (is_irap) {
            ++keyframes_;
        }
        bytes_ += annexb.size();

        if (t_mono_ns - last_flush_mono_ns_ >= 500'000'000LL) {
            (void)av_write_frame(fmt_ctx_, nullptr);
            avio_flush(fmt_ctx_->pb);
            last_flush_mono_ns_ = t_mono_ns;
        }
        return {};
    }

    core::Result<void> flush() {
        if (!open_ || fmt_ctx_ == nullptr || fmt_ctx_->pb == nullptr) {
            return {};
        }
        (void)av_write_frame(fmt_ctx_, nullptr);
        avio_flush(fmt_ctx_->pb);
        return {};
    }

    core::Result<void> close() {
        if (!open_) {
            cleanup();
            return {};
        }
        core::Error first_error{};
        if (fmt_ctx_ != nullptr) {
            const int rc = av_write_trailer(fmt_ctx_);
            if (rc < 0) {
                first_error =
                    core::make_error(core::ErrorCode::Io, "mkv av_write_trailer failed", -rc);
            }
            if (fmt_ctx_->pb != nullptr) {
                avio_flush(fmt_ctx_->pb);
                const int crc = avio_closep(&fmt_ctx_->pb);
                if (crc < 0 && first_error.code == core::ErrorCode::None) {
                    first_error =
                        core::make_error(core::ErrorCode::Io, "mkv avio_closep failed", -crc);
                }
            }
        }
        cleanup();
        open_ = false;
        if (first_error.code != core::ErrorCode::None) {
            return tl::make_unexpected(first_error);
        }
        return {};
    }

    [[nodiscard]] bool is_open() const noexcept { return open_; }
    [[nodiscard]] std::int64_t first_frame_mono_ns() const noexcept { return first_frame_mono_ns_; }
    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    [[nodiscard]] std::uint64_t frames() const noexcept { return frames_; }
    [[nodiscard]] std::uint64_t keyframes() const noexcept { return keyframes_; }
    [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }

private:
    core::Result<void> open_muxer(
        std::span<const std::byte> extradata_annexb, std::uint32_t width, std::uint32_t height) {
        av_log_set_level(AV_LOG_ERROR);

        if (avformat_alloc_output_context2(&fmt_ctx_, nullptr, "matroska", path_.c_str()) < 0
            || fmt_ctx_ == nullptr) {
            cleanup();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv alloc output context failed"));
        }

        stream_ = avformat_new_stream(fmt_ctx_, nullptr);
        if (stream_ == nullptr) {
            cleanup();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv avformat_new_stream failed"));
        }

        width_ = width > 0 ? width : 1920U;
        height_ = height > 0 ? height : 1080U;

        stream_->id = 0;
        stream_->time_base = AVRational{1, 1000};
        stream_->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
        stream_->codecpar->codec_id = AV_CODEC_ID_HEVC;
        stream_->codecpar->width = static_cast<int>(width_);
        stream_->codecpar->height = static_cast<int>(height_);

        auto* extra = static_cast<std::uint8_t*>(
            av_mallocz(extradata_annexb.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if (extra == nullptr) {
            cleanup();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv extradata alloc failed"));
        }
        std::memcpy(extra, extradata_annexb.data(), extradata_annexb.size());
        stream_->codecpar->extradata = extra;
        stream_->codecpar->extradata_size = static_cast<int>(extradata_annexb.size());

        if (avio_open(&fmt_ctx_->pb, path_.c_str(), AVIO_FLAG_WRITE) < 0) {
            cleanup();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv avio_open failed"));
        }

        AVDictionary* opts = nullptr;
        (void)av_dict_set(&opts, "cluster_time_limit", "1000", 0);
        (void)av_dict_set(&opts, "flush_packets", "1", 0);
        const int rc = avformat_write_header(fmt_ctx_, &opts);
        av_dict_free(&opts);
        if (rc < 0) {
            cleanup();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "mkv avformat_write_header failed", -rc));
        }

        open_ = true;
        return {};
    }

    void cleanup() noexcept {
        if (fmt_ctx_ != nullptr) {
            if (fmt_ctx_->pb != nullptr) {
                avio_closep(&fmt_ctx_->pb);
            }
            avformat_free_context(fmt_ctx_);
            fmt_ctx_ = nullptr;
            stream_ = nullptr;
        }
    }

    std::string path_;
    std::int64_t session_start_mono_ns_{0};
    AVFormatContext* fmt_ctx_{nullptr};
    AVStream* stream_{nullptr};
    bool open_{false};
    bool has_last_pts_{false};
    std::int64_t last_pts_ms_{0};
    std::int64_t first_frame_mono_ns_{0};
    std::int64_t last_flush_mono_ns_{0};
    std::uint32_t width_{0};
    std::uint32_t height_{0};
    std::uint64_t frames_{0};
    std::uint64_t keyframes_{0};
    std::uint64_t bytes_{0};
};

} // namespace terminal::record
