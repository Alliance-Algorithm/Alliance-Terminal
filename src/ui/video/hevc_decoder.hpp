#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
}

#include "core/clock.hpp"
#include "core/error.hpp"
#include "ui/video/video_client.hpp"
#include "video/hevc_nal.hpp"
#include "video/protocol.hpp"

namespace terminal::ui::video {

enum class DecoderBackend : std::uint8_t {
    None = 0,
    VaApi,
    Software,
};

inline constexpr std::string_view decoder_backend_name(DecoderBackend backend) noexcept {
    switch (backend) {
    case DecoderBackend::None: return "NONE";
    case DecoderBackend::VaApi: return "VA-API";
    case DecoderBackend::Software: return "SW";
    }
    return "NONE";
}

enum class PixelFormat : std::uint8_t {
    Nv12 = 0,
    Yuv420p = 1,
};

// 解码输出帧（零 sws_scale / 零 RGB 转换，直接承载 NV12 或 YUV420P 平面数据供 QVideoSink 上 GPU）。
struct DecodedFrame {
    int width{0};
    int height{0};
    PixelFormat format{PixelFormat::Yuv420p};
    DecoderBackend backend{DecoderBackend::Software};
    std::uint16_t frame_id{0};
    std::int64_t first_pkt_mono_ns{0};
    std::int64_t assembled_mono_ns{0};
    std::int64_t sent_mono_ns{0};
    std::int64_t recv_mono_ns{0};
    std::int64_t decoded_mono_ns{0};

    // 平面紧密打包：NV12 -> plane0(Y: w*h), plane1(UV: w*(h/2));
    // YUV420P -> plane0(Y: w*h), plane1(U: (w/2)*(h/2)), plane2(V: (w/2)*(h/2))。
    std::vector<std::uint8_t> y_plane;
    std::vector<std::uint8_t> u_or_uv_plane;
    std::vector<std::uint8_t> v_plane;
};

struct DecoderConfig {
    bool prefer_vaapi{true};
    std::string vaapi_device{"/dev/dri/renderD128"};
    int sw_threads{0}; // 0 自动选 min(4, hardware_concurrency)
};

struct DecoderStats {
    DecoderBackend backend{DecoderBackend::None};
    int width{0};
    int height{0};
    double fps{0.0};
    double bitrate_kbps{0.0};
    double latency_p50_ms{0.0};
    double latency_p99_ms{0.0};
    std::uint64_t frames_decoded{0};
    std::uint64_t frames_dropped{0};
    std::uint64_t decode_errors{0};
    std::uint64_t vaapi_fallbacks{0};
};

// 低延迟 HEVC 解码器（单线程，零 av_parser_parse2，零 sws_scale）：
// - 直接将重组后的完整 Annex-B 访问单元构造为 AVPacket 送入 avcodec_send_packet；
// - 优先 VA-API 核显硬解，初始化失败或运行期持续错误时自动无缝回退 FF_THREAD_SLICE 软解；
// - 严格执行 GOP 完整性守卫：遇断流/错误即清状态等待下一带参数集的 IRAP，保障稳定出画不花屏。
class HevcDecoder {
public:
    explicit HevcDecoder(DecoderConfig config = {})
        : config_{std::move(config)} {}

    ~HevcDecoder() { close(); }

    HevcDecoder(const HevcDecoder&) = delete;
    HevcDecoder& operator=(const HevcDecoder&) = delete;
    HevcDecoder(HevcDecoder&&) = delete;
    HevcDecoder& operator=(HevcDecoder&&) = delete;

    core::Result<void> open() {
        close();
        av_log_set_level(AV_LOG_ERROR);

        if (config_.prefer_vaapi) {
            if (try_open_vaapi()) {
                return {};
            }
            ++vaapi_fallbacks_;
        }
        return open_software();
    }

    void close() noexcept {
        if (sw_frame_ != nullptr) {
            av_frame_free(&sw_frame_);
        }
        if (frame_ != nullptr) {
            av_frame_free(&frame_);
        }
        if (pkt_ != nullptr) {
            av_packet_free(&pkt_);
        }
        if (codec_ctx_ != nullptr) {
            avcodec_free_context(&codec_ctx_);
        }
        if (hw_device_ctx_ != nullptr) {
            av_buffer_unref(&hw_device_ctx_);
        }
        backend_ = DecoderBackend::None;
        awaiting_irap_ = true;
        consecutive_errors_ = 0;
    }

    void reset_gop_sync() noexcept {
        if (codec_ctx_ != nullptr) {
            avcodec_flush_buffers(codec_ctx_);
        }
        awaiting_irap_ = true;
    }

    // 输入完整 HEVC Annex-B 访问单元；若成功解出画面则填入 out 并返回
    // true（连续解出多帧只保留最新帧）。
    bool decode_access_unit(const StreamFrame& input, DecodedFrame& out) {
        if (codec_ctx_ == nullptr || input.payload.empty()) {
            return false;
        }

        const auto nal_info = terminal::video::inspect_hevc_access_unit(input.payload);
        (void)param_cache_.update(input.payload, nal_info);

        const bool is_irap =
            nal_info.is_irap || ((input.header.flags & terminal::video::kFlagIrap) != 0);
        const bool has_discontinuity =
            (input.header.flags & terminal::video::kFlagDiscontinuity) != 0;

        if (has_discontinuity) {
            avcodec_flush_buffers(codec_ctx_);
            awaiting_irap_ = true;
        }

        if (awaiting_irap_) {
            if (!is_irap) {
                ++frames_dropped_;
                return false;
            }
            if (!nal_info.has_all_param_sets() && !param_cache_.complete()) {
                ++frames_dropped_;
                return false;
            }
            awaiting_irap_ = false;
        }

        std::span<const std::byte> feed = input.payload;
        if (is_irap && !nal_info.has_all_param_sets()
            && param_cache_.prepend_missing_into(input.payload, nal_info, prepend_buf_)) {
            feed = prepend_buf_;
        }

        av_packet_unref(pkt_);
        if (av_new_packet(pkt_, static_cast<int>(feed.size())) < 0) {
            return false;
        }
        std::memcpy(pkt_->data, feed.data(), feed.size());
        pkt_->pts = static_cast<std::int64_t>(input.header.seq);
        pkt_->dts = pkt_->pts;

        const int send_rc = avcodec_send_packet(codec_ctx_, pkt_);
        av_packet_unref(pkt_);
        if (send_rc < 0) {
            handle_decode_error();
            return false;
        }

        bool produced = false;
        for (;;) {
            av_frame_unref(frame_);
            const int recv_rc = avcodec_receive_frame(codec_ctx_, frame_);
            if (recv_rc == AVERROR(EAGAIN) || recv_rc == AVERROR_EOF) {
                break;
            }
            if (recv_rc < 0) {
                handle_decode_error();
                return false;
            }

            const AVFrame* cpu_frame = frame_;
            if (frame_->format == AV_PIX_FMT_VAAPI) {
                av_frame_unref(sw_frame_);
                sw_frame_->format = AV_PIX_FMT_NV12;
                if (av_hwframe_transfer_data(sw_frame_, frame_, 0) < 0) {
                    handle_decode_error();
                    return false;
                }
                cpu_frame = sw_frame_;
            }

            if (copy_yuv_frame(cpu_frame, input, out)) {
                produced = true;
                consecutive_errors_ = 0;
            }
        }

        if (produced) {
            ++frames_decoded_;
        }
        return produced;
    }

    [[nodiscard]] DecoderBackend backend() const noexcept { return backend_; }
    [[nodiscard]] std::uint64_t frames_decoded() const noexcept { return frames_decoded_; }
    [[nodiscard]] std::uint64_t frames_dropped() const noexcept { return frames_dropped_; }
    [[nodiscard]] std::uint64_t decode_errors() const noexcept { return decode_errors_; }
    [[nodiscard]] std::uint64_t vaapi_fallbacks() const noexcept { return vaapi_fallbacks_; }
    [[nodiscard]] bool awaiting_irap() const noexcept { return awaiting_irap_; }

private:
    static AVPixelFormat
        select_vaapi_pix_fmt(AVCodecContext* /*ctx*/, const AVPixelFormat* pix_fmts) noexcept {
        for (const AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == AV_PIX_FMT_VAAPI) {
                return AV_PIX_FMT_VAAPI;
            }
        }
        return pix_fmts != nullptr ? pix_fmts[0] : AV_PIX_FMT_NONE;
    }

    bool allocate_common(const AVCodec* codec) noexcept {
        codec_ctx_ = avcodec_alloc_context3(codec);
        frame_ = av_frame_alloc();
        sw_frame_ = av_frame_alloc();
        pkt_ = av_packet_alloc();
        return codec_ctx_ != nullptr && frame_ != nullptr && sw_frame_ != nullptr
            && pkt_ != nullptr;
    }

    bool try_open_vaapi() noexcept {
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
        if (codec == nullptr) {
            return false;
        }
        const char* env_dev = std::getenv("LIBVA_DRM_DEVICE");
        const std::string device =
            (env_dev != nullptr && *env_dev != '\0') ? std::string{env_dev} : config_.vaapi_device;
        if (av_hwdevice_ctx_create(
                &hw_device_ctx_, AV_HWDEVICE_TYPE_VAAPI, device.empty() ? nullptr : device.c_str(),
                nullptr, 0)
            < 0) {
            close();
            return false;
        }
        if (!allocate_common(codec)) {
            close();
            return false;
        }
        codec_ctx_->hw_device_ctx = av_buffer_ref(hw_device_ctx_);
        codec_ctx_->get_format = &select_vaapi_pix_fmt;
        codec_ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
        codec_ctx_->flags2 |= AV_CODEC_FLAG2_FAST;

        if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
            close();
            return false;
        }
        backend_ = DecoderBackend::VaApi;
        awaiting_irap_ = true;
        consecutive_errors_ = 0;
        return true;
    }

    core::Result<void> open_software() {
        close();
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
        if (codec == nullptr) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "FFmpeg HEVC decoder not found"));
        }
        if (!allocate_common(codec)) {
            close();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "FFmpeg decoder context alloc failed"));
        }
        const unsigned int hw_conc = std::thread::hardware_concurrency();
        const int threads = config_.sw_threads > 0 ? config_.sw_threads
                                                   : static_cast<int>(std::clamp(hw_conc, 1U, 4U));
        codec_ctx_->thread_type = FF_THREAD_SLICE;
        codec_ctx_->thread_count = threads;
        codec_ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
        codec_ctx_->flags2 |= AV_CODEC_FLAG2_FAST;

        if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
            close();
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "FFmpeg software HEVC open failed"));
        }
        backend_ = DecoderBackend::Software;
        awaiting_irap_ = true;
        consecutive_errors_ = 0;
        return {};
    }

    void handle_decode_error() noexcept {
        ++decode_errors_;
        ++consecutive_errors_;
        if (codec_ctx_ != nullptr) {
            avcodec_flush_buffers(codec_ctx_);
        }
        awaiting_irap_ = true;

        // VA-API 持续报错时自动降级软解，保证稳定出画。
        if (backend_ == DecoderBackend::VaApi && consecutive_errors_ >= 3) {
            ++vaapi_fallbacks_;
            (void)open_software();
        }
    }

    bool copy_yuv_frame(const AVFrame* src, const StreamFrame& input, DecodedFrame& out) const {
        if (src == nullptr || src->width <= 0 || src->height <= 0) {
            return false;
        }
        const int w = src->width;
        const int h = src->height;
        const int ch = (h + 1) / 2;
        const int cw = (w + 1) / 2;

        if (src->format == AV_PIX_FMT_NV12) {
            out.format = PixelFormat::Nv12;
            out.y_plane.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
            for (int y = 0; y < h; ++y) {
                std::memcpy(
                    out.y_plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w),
                    src->data[0] + static_cast<std::ptrdiff_t>(y) * src->linesize[0],
                    static_cast<std::size_t>(w));
            }
            const std::size_t uv_row_bytes = static_cast<std::size_t>(cw) * 2U;
            out.u_or_uv_plane.resize(uv_row_bytes * static_cast<std::size_t>(ch));
            for (int y = 0; y < ch; ++y) {
                std::memcpy(
                    out.u_or_uv_plane.data() + static_cast<std::size_t>(y) * uv_row_bytes,
                    src->data[1] + static_cast<std::ptrdiff_t>(y) * src->linesize[1], uv_row_bytes);
            }
            out.v_plane.clear();
        } else if (src->format == AV_PIX_FMT_YUV420P || src->format == AV_PIX_FMT_YUVJ420P) {
            out.format = PixelFormat::Yuv420p;
            out.y_plane.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
            for (int y = 0; y < h; ++y) {
                std::memcpy(
                    out.y_plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w),
                    src->data[0] + static_cast<std::ptrdiff_t>(y) * src->linesize[0],
                    static_cast<std::size_t>(w));
            }
            out.u_or_uv_plane.resize(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch));
            out.v_plane.resize(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch));
            for (int y = 0; y < ch; ++y) {
                std::memcpy(
                    out.u_or_uv_plane.data()
                        + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw),
                    src->data[1] + static_cast<std::ptrdiff_t>(y) * src->linesize[1],
                    static_cast<std::size_t>(cw));
                std::memcpy(
                    out.v_plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw),
                    src->data[2] + static_cast<std::ptrdiff_t>(y) * src->linesize[2],
                    static_cast<std::size_t>(cw));
            }
        } else {
            return false;
        }

        out.width = w;
        out.height = h;
        out.backend = backend_;
        out.frame_id = input.header.frame_id;
        out.first_pkt_mono_ns = input.header.first_pkt_mono_ns;
        out.assembled_mono_ns = input.header.assembled_mono_ns;
        out.sent_mono_ns = input.header.sent_mono_ns;
        out.recv_mono_ns = input.recv_mono_ns;
        out.decoded_mono_ns = core::now_ns();
        return true;
    }

    DecoderConfig config_{};
    AVBufferRef* hw_device_ctx_{nullptr};
    AVCodecContext* codec_ctx_{nullptr};
    AVFrame* frame_{nullptr};
    AVFrame* sw_frame_{nullptr};
    AVPacket* pkt_{nullptr};
    DecoderBackend backend_{DecoderBackend::None};
    terminal::video::ParamSetCache param_cache_;
    std::vector<std::byte> prepend_buf_;
    bool awaiting_irap_{true};
    std::uint32_t consecutive_errors_{0};
    std::uint64_t frames_decoded_{0};
    std::uint64_t frames_dropped_{0};
    std::uint64_t decode_errors_{0};
    std::uint64_t vaapi_fallbacks_{0};
};

// 异步图传解码管线：VideoClient 接收线程 -> 有界 GOP 保全队列 -> 独立解码线程 -> 上屏回调。
class AsyncVideoPipeline {
public:
    using DecodedCallback = std::function<void(DecodedFrame&&)>;
    using ConnectionCallback = std::function<void(bool)>;

    AsyncVideoPipeline(
        VideoClientConfig client_cfg, DecoderConfig decoder_cfg, DecodedCallback on_decoded,
        ConnectionCallback on_conn = {})
        : decoder_cfg_{std::move(decoder_cfg)}
        , on_decoded_{std::move(on_decoded)}
        , on_conn_{std::move(on_conn)}
        , client_{
              std::move(client_cfg), [this](StreamFrame&& f) { enqueue_frame(std::move(f)); },
              [this](bool up) { handle_connection(up); }} {}

    ~AsyncVideoPipeline() { stop(); }

    AsyncVideoPipeline(const AsyncVideoPipeline&) = delete;
    AsyncVideoPipeline& operator=(const AsyncVideoPipeline&) = delete;
    AsyncVideoPipeline(AsyncVideoPipeline&&) = delete;
    AsyncVideoPipeline& operator=(AsyncVideoPipeline&&) = delete;

    void start() {
        if (running_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        decode_thread_ =
            std::jthread([this](std::stop_token token) { decode_loop(std::move(token)); });
        client_.start();
    }

    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        client_.stop();
        decode_thread_.request_stop();
        queue_cv_.notify_all();
        if (decode_thread_.joinable()) {
            decode_thread_.join();
        }
    }

    // 供 UI 线程在 QVideoSink::setVideoFrame 完成后上报真实上屏总延迟。
    void record_present_latency(std::int64_t first_pkt_mono_ns, std::int64_t presented_mono_ns) {
        if (first_pkt_mono_ns <= 0 || presented_mono_ns < first_pkt_mono_ns) {
            return;
        }
        const double ms = static_cast<double>(presented_mono_ns - first_pkt_mono_ns) / 1e6;
        if (ms > 60000.0) {
            return;
        }
        std::lock_guard lock{stats_mutex_};
        present_latency_ms_[latency_pos_] = ms;
        latency_pos_ = (latency_pos_ + 1U) % kLatencyWindow;
        latency_count_ = std::min(kLatencyWindow, latency_count_ + 1U);
    }

    [[nodiscard]] DecoderStats stats() const {
        std::lock_guard lock{stats_mutex_};
        DecoderStats s = stats_;
        if (latency_count_ > 0) {
            std::array<double, kLatencyWindow> sorted{};
            std::copy_n(present_latency_ms_.begin(), latency_count_, sorted.begin());
            const auto end_it = sorted.begin() + static_cast<std::ptrdiff_t>(latency_count_);
            std::sort(sorted.begin(), end_it);
            s.latency_p50_ms =
                sorted[static_cast<std::size_t>(0.50 * static_cast<double>(latency_count_ - 1U))];
            s.latency_p99_ms =
                sorted[static_cast<std::size_t>(0.99 * static_cast<double>(latency_count_ - 1U))];
        }
        return s;
    }

    [[nodiscard]] bool connected() const noexcept { return client_.connected(); }

private:
    static constexpr std::size_t kMaxInputQueue = 4;
    static constexpr std::size_t kLatencyWindow = 256;

    void handle_connection(bool up) {
        if (!up) {
            std::lock_guard lock{queue_mutex_};
            queue_.clear();
            drop_until_irap_ = true;
        }
        if (on_conn_) {
            on_conn_(up);
        }
    }

    void enqueue_frame(StreamFrame&& frame) {
        const bool is_irap = (frame.header.flags & terminal::video::kFlagIrap) != 0;
        {
            std::lock_guard lock{queue_mutex_};
            if (drop_until_irap_) {
                if (!is_irap) {
                    ++queue_dropped_;
                    return;
                }
                drop_until_irap_ = false;
                frame.header.flags |= terminal::video::kFlagDiscontinuity;
            }
            if (is_irap && !queue_.empty()) {
                // 新 IRAP 到来且已有积压：跳过旧 GOP 积压帧直接保新且不花屏。
                queue_dropped_ += queue_.size();
                queue_.clear();
                frame.header.flags |= terminal::video::kFlagDiscontinuity;
            } else if (queue_.size() >= kMaxInputQueue) {
                // 非 IRAP 积压满：清旧队列并转入等下一 IRAP，严守 GOP 完整性。
                queue_dropped_ += queue_.size() + 1U;
                queue_.clear();
                drop_until_irap_ = true;
                return;
            }
            queue_.push_back(std::move(frame));
        }
        queue_cv_.notify_one();
    }

    void decode_loop(std::stop_token token) {
        HevcDecoder decoder{decoder_cfg_};
        if (auto res = decoder.open(); !res) {
            return;
        }

        {
            std::lock_guard lock{stats_mutex_};
            stats_.backend = decoder.backend();
        }

        std::int64_t window_start_ns = core::now_ns();
        std::uint64_t window_frames = 0;
        std::uint64_t window_bytes = 0;

        while (!token.stop_requested() && running_.load(std::memory_order_acquire)) {
            StreamFrame item{};
            {
                std::unique_lock lock{queue_mutex_};
                queue_cv_.wait(lock, [&] {
                    return token.stop_requested() || !running_.load(std::memory_order_acquire)
                        || !queue_.empty();
                });
                if (token.stop_requested() || !running_.load(std::memory_order_acquire)) {
                    break;
                }
                item = std::move(queue_.front());
                queue_.pop_front();
            }

            const std::size_t au_bytes = item.payload.size();
            DecodedFrame decoded{};
            if (decoder.decode_access_unit(item, decoded)) {
                ++window_frames;
                window_bytes += au_bytes;

                const std::int64_t now_ns = core::now_ns();
                const std::int64_t elapsed_ns = now_ns - window_start_ns;
                double fps_val = 0.0;
                double kbps_val = 0.0;
                bool update_rates = false;
                if (elapsed_ns >= 1'000'000'000LL) {
                    const double sec = static_cast<double>(elapsed_ns) / 1e9;
                    fps_val = static_cast<double>(window_frames) / sec;
                    kbps_val = (static_cast<double>(window_bytes) * 8.0) / (sec * 1000.0);
                    window_frames = 0;
                    window_bytes = 0;
                    window_start_ns = now_ns;
                    update_rates = true;
                }

                {
                    std::lock_guard lock{stats_mutex_};
                    stats_.backend = decoder.backend();
                    stats_.width = decoded.width;
                    stats_.height = decoded.height;
                    stats_.frames_decoded = decoder.frames_decoded();
                    stats_.frames_dropped = decoder.frames_dropped() + queue_dropped_.load();
                    stats_.decode_errors = decoder.decode_errors();
                    stats_.vaapi_fallbacks = decoder.vaapi_fallbacks();
                    if (update_rates) {
                        stats_.fps = fps_val;
                        stats_.bitrate_kbps = kbps_val;
                    }
                }

                if (on_decoded_) {
                    on_decoded_(std::move(decoded));
                }
            }
        }
    }

    DecoderConfig decoder_cfg_{};
    DecodedCallback on_decoded_{};
    ConnectionCallback on_conn_{};
    VideoClient client_;

    std::atomic<bool> running_{false};
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<StreamFrame> queue_;
    bool drop_until_irap_{true};
    std::atomic<std::uint64_t> queue_dropped_{0};
    std::jthread decode_thread_;

    mutable std::mutex stats_mutex_;
    DecoderStats stats_{};
    std::array<double, kLatencyWindow> present_latency_ms_{};
    std::size_t latency_pos_{0};
    std::size_t latency_count_{0};
};

} // namespace terminal::ui::video
