#pragma once

#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoSink>

#include "core/clock.hpp"
#include "core/log.hpp"
#include "ui/video/hevc_decoder.hpp"

namespace terminal::ui::video {

// 前端图传渲染控制器（M3 grid 图传卡 & hud 底层视口共用；M5 回放直接复用）：
// - 将解码输出的 NV12 / YUV420P 直接送入 Qt6 QVideoSink（GPU 完成 YUV->RGB、缩放与 180° 旋转）；
// - GUI 线程合帧提交：仅提交最新一帧，避免高帧率下阻塞事件循环；
// - 缓存最近上屏帧：在 grid ↔ hud 切换 VideoOutput 时立即补绘，消除切换瞬间黑屏。
class VideoSurfaceController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVideoSink* videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    Q_PROPERTY(bool videoConnected READ videoConnected NOTIFY statsChanged)
    Q_PROPERTY(QString decoderBackend READ decoderBackend NOTIFY statsChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY statsChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY statsChanged)
    Q_PROPERTY(double fps READ fps NOTIFY statsChanged)
    Q_PROPERTY(double bitrateKbps READ bitrateKbps NOTIFY statsChanged)
    Q_PROPERTY(double latencyP50Ms READ latencyP50Ms NOTIFY statsChanged)
    Q_PROPERTY(double latencyP99Ms READ latencyP99Ms NOTIFY statsChanged)
    Q_PROPERTY(quint64 framesDecoded READ framesDecoded NOTIFY statsChanged)
    Q_PROPERTY(quint64 framesDropped READ framesDropped NOTIFY statsChanged)
    Q_PROPERTY(int rotationDeg READ rotationDeg WRITE setRotationDeg NOTIFY rotationDegChanged)

public:
    explicit VideoSurfaceController(
        std::string video_socket_path, bool prefer_vaapi = true, QObject* parent = nullptr)
        : QObject(parent)
        , video_socket_path_{std::move(video_socket_path)}
        , prefer_vaapi_{prefer_vaapi} {
        stats_timer_.setInterval(250);
        connect(&stats_timer_, &QTimer::timeout, this, &VideoSurfaceController::refreshStats);
    }

    ~VideoSurfaceController() override { stop(); }

    void start() {
        if (!pipeline_) {
            VideoClientConfig vcfg{};
            vcfg.socket_path = video_socket_path_;
            DecoderConfig dcfg{};
            dcfg.prefer_vaapi = prefer_vaapi_;
            pipeline_ = std::make_unique<AsyncVideoPipeline>(
                std::move(vcfg), std::move(dcfg),
                [this](DecodedFrame&& frame) { onDecodedFrame(std::move(frame)); },
                [this](bool up) { onVideoConnection(up); });
        }
        pipeline_->start();
        stats_timer_.start();
    }

    void stop() {
        stats_timer_.stop();
        if (pipeline_) {
            pipeline_->stop();
        }
    }

    [[nodiscard]] QVideoSink* videoSink() const noexcept { return sink_.data(); }

    void setVideoSink(QVideoSink* sink) {
        if (sink_.data() == sink) {
            return;
        }
        sink_ = sink;
        if (sink_ && last_presented_frame_.has_value()) {
            sink_->setVideoFrame(*last_presented_frame_);
        }
        emit videoSinkChanged();
    }

    [[nodiscard]] bool videoConnected() const noexcept { return video_connected_; }
    [[nodiscard]] QString decoderBackend() const { return decoder_backend_; }
    [[nodiscard]] int videoWidth() const noexcept { return video_width_; }
    [[nodiscard]] int videoHeight() const noexcept { return video_height_; }
    [[nodiscard]] double fps() const noexcept { return fps_; }
    [[nodiscard]] double bitrateKbps() const noexcept { return bitrate_kbps_; }
    [[nodiscard]] double latencyP50Ms() const noexcept { return latency_p50_ms_; }
    [[nodiscard]] double latencyP99Ms() const noexcept { return latency_p99_ms_; }
    [[nodiscard]] quint64 framesDecoded() const noexcept { return frames_decoded_; }
    [[nodiscard]] quint64 framesDropped() const noexcept { return frames_dropped_; }
    [[nodiscard]] int rotationDeg() const noexcept { return rotation_deg_; }

    void setRotationDeg(int deg) {
        const int normalized = (deg == 180) ? 180 : 0;
        if (rotation_deg_ == normalized) {
            return;
        }
        rotation_deg_ = normalized;
        emit rotationDegChanged();
    }

    Q_INVOKABLE void toggleRotation() { setRotationDeg(rotation_deg_ == 0 ? 180 : 0); }

signals:
    void videoSinkChanged();
    void statsChanged();
    void rotationDegChanged();

private:
    struct PendingPresentation {
        QVideoFrame frame;
        std::int64_t first_pkt_mono_ns{0};
    };

    static std::optional<QVideoFrame> toQVideoFrame(const DecodedFrame& src) {
        if (src.width <= 0 || src.height <= 0) {
            return std::nullopt;
        }
        const auto qfmt = src.format == PixelFormat::Nv12 ? QVideoFrameFormat::Format_NV12
                                                          : QVideoFrameFormat::Format_YUV420P;
        QVideoFrameFormat fmt(QSize(src.width, src.height), qfmt);
        QVideoFrame out(fmt);
        if (!out.map(QVideoFrame::WriteOnly)) {
            return std::nullopt;
        }

        const int w = src.width;
        const int h = src.height;
        const int ch = (h + 1) / 2;
        const int cw = (w + 1) / 2;

        auto* dst_y = out.bits(0);
        const int dst_y_stride = out.bytesPerLine(0);
        for (int y = 0; y < h; ++y) {
            std::memcpy(
                dst_y + static_cast<std::ptrdiff_t>(y) * dst_y_stride,
                src.y_plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w),
                static_cast<std::size_t>(w));
        }

        if (src.format == PixelFormat::Nv12) {
            auto* dst_uv = out.bits(1);
            const int dst_uv_stride = out.bytesPerLine(1);
            const std::size_t row_bytes = static_cast<std::size_t>(cw) * 2U;
            for (int y = 0; y < ch; ++y) {
                std::memcpy(
                    dst_uv + static_cast<std::ptrdiff_t>(y) * dst_uv_stride,
                    src.u_or_uv_plane.data() + static_cast<std::size_t>(y) * row_bytes, row_bytes);
            }
        } else {
            auto* dst_u = out.bits(1);
            auto* dst_v = out.bits(2);
            const int dst_u_stride = out.bytesPerLine(1);
            const int dst_v_stride = out.bytesPerLine(2);
            for (int y = 0; y < ch; ++y) {
                std::memcpy(
                    dst_u + static_cast<std::ptrdiff_t>(y) * dst_u_stride,
                    src.u_or_uv_plane.data()
                        + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw),
                    static_cast<std::size_t>(cw));
                std::memcpy(
                    dst_v + static_cast<std::ptrdiff_t>(y) * dst_v_stride,
                    src.v_plane.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw),
                    static_cast<std::size_t>(cw));
            }
        }

        out.unmap();
        return out;
    }

    void onDecodedFrame(DecodedFrame&& decoded) {
        auto qframe = toQVideoFrame(decoded);
        if (!qframe.has_value()) {
            return;
        }
        bool schedule = false;
        {
            std::lock_guard lock{pending_mutex_};
            pending_frame_ = PendingPresentation{std::move(*qframe), decoded.first_pkt_mono_ns};
            if (!present_scheduled_) {
                present_scheduled_ = true;
                schedule = true;
            }
        }
        if (schedule) {
            QMetaObject::invokeMethod(
                this, &VideoSurfaceController::presentLatestFrame, Qt::QueuedConnection);
        }
    }

    void presentLatestFrame() {
        std::optional<PendingPresentation> item;
        {
            std::lock_guard lock{pending_mutex_};
            item = std::move(pending_frame_);
            pending_frame_.reset();
            present_scheduled_ = false;
        }
        if (item.has_value()) {
            last_presented_frame_ = item->frame;
            if (sink_) {
                sink_->setVideoFrame(item->frame);
                if (pipeline_) {
                    pipeline_->record_present_latency(item->first_pkt_mono_ns, core::now_ns());
                }
            }
        }
    }

    void onVideoConnection(bool up) {
        QMetaObject::invokeMethod(
            this,
            [this, up]() {
                if (video_connected_ != up) {
                    video_connected_ = up;
                    emit statsChanged();
                }
            },
            Qt::QueuedConnection);
    }

    void refreshStats() {
        if (!pipeline_) {
            return;
        }
        const auto s = pipeline_->stats();
        video_connected_ = pipeline_->connected();
        decoder_backend_ = QString::fromUtf8(
            decoder_backend_name(s.backend).data(),
            static_cast<qsizetype>(decoder_backend_name(s.backend).size()));
        video_width_ = s.width;
        video_height_ = s.height;
        fps_ = s.fps;
        bitrate_kbps_ = s.bitrate_kbps;
        latency_p50_ms_ = s.latency_p50_ms;
        latency_p99_ms_ = s.latency_p99_ms;
        frames_decoded_ = s.frames_decoded;
        frames_dropped_ = s.frames_dropped;
        if (!logged_first_frame_ && frames_decoded_ > 0) {
            logged_first_frame_ = true;
            core::log_info(
                core::kLogVideo, "client decoded first frame backend={} size={}x{}",
                decoder_backend_.toStdString(), video_width_, video_height_);
        }
        emit statsChanged();
    }

    std::string video_socket_path_;
    bool prefer_vaapi_{true};

    QPointer<QVideoSink> sink_;
    std::optional<QVideoFrame> last_presented_frame_;
    std::unique_ptr<AsyncVideoPipeline> pipeline_;
    QTimer stats_timer_;

    std::mutex pending_mutex_;
    std::optional<PendingPresentation> pending_frame_;
    bool present_scheduled_{false};

    bool video_connected_{false};
    QString decoder_backend_{QStringLiteral("INIT")};
    int video_width_{0};
    int video_height_{0};
    double fps_{0.0};
    double bitrate_kbps_{0.0};
    double latency_p50_ms_{0.0};
    double latency_p99_ms_{0.0};
    quint64 frames_decoded_{0};
    quint64 frames_dropped_{0};
    int rotation_deg_{0};
    bool logged_first_frame_{false};
};

} // namespace terminal::ui::video
