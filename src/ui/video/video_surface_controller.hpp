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
#include "ui/video/hevc_decoder.hpp"
#include "uilink/ui_client.hpp"

namespace terminal::ui::video {

// 前端图传渲染控制器（M2 预览窗 & M3/M4 图传卡片共用）：
// - 将解码输出的 NV12 / YUV420P 直接送入 Qt6 QVideoSink（GPU 完成 YUV->RGB、缩放及 180° 旋转）；
// - GUI 线程合帧提交：仅提交最新一帧，避免高帧率下阻塞事件循环；
// - 同时挂载 UiClient（50ms 轮询）以驱动录制启停与健康度/磁盘告警展示。
class VideoSurfaceController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVideoSink* videoSink READ videoSink WRITE setVideoSink NOTIFY videoSinkChanged)
    Q_PROPERTY(bool videoConnected READ videoConnected NOTIFY statsChanged)
    Q_PROPERTY(bool uiConnected READ uiConnected NOTIFY uiStateChanged)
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
    Q_PROPERTY(bool recordActive READ recordActive NOTIFY uiStateChanged)
    Q_PROPERTY(bool diskWarning READ diskWarning NOTIFY uiStateChanged)
    Q_PROPERTY(QString sessionDir READ sessionDir NOTIFY uiStateChanged)

public:
    explicit VideoSurfaceController(
        std::string video_socket_path, std::string ui_socket_path, bool prefer_vaapi = true,
        QObject* parent = nullptr)
        : QObject(parent)
        , video_socket_path_{std::move(video_socket_path)}
        , ui_socket_path_{std::move(ui_socket_path)}
        , prefer_vaapi_{prefer_vaapi} {
        if (!ui_socket_path_.empty()) {
            UiClientConfig ucfg{};
            ucfg.socket_path = ui_socket_path_;
            ui_client_ = std::make_unique<UiClient>(std::move(ucfg));
        }

        ui_timer_.setInterval(50);
        connect(&ui_timer_, &QTimer::timeout, this, &VideoSurfaceController::pollUi);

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
        if (ui_client_) {
            ui_timer_.start();
        }
        stats_timer_.start();
    }

    void stop() {
        stats_timer_.stop();
        ui_timer_.stop();
        if (pipeline_) {
            pipeline_->stop();
        }
        if (ui_client_) {
            ui_client_->close();
        }
    }

    [[nodiscard]] QVideoSink* videoSink() const noexcept { return sink_.data(); }

    void setVideoSink(QVideoSink* sink) {
        if (sink_.data() == sink) {
            return;
        }
        sink_ = sink;
        emit videoSinkChanged();
    }

    [[nodiscard]] bool videoConnected() const noexcept { return video_connected_; }
    [[nodiscard]] bool uiConnected() const noexcept { return ui_connected_; }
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
    [[nodiscard]] bool recordActive() const noexcept { return record_active_; }
    [[nodiscard]] bool diskWarning() const noexcept { return disk_warning_; }
    [[nodiscard]] QString sessionDir() const { return session_dir_; }

    void setRotationDeg(int deg) {
        const int normalized = (deg == 180) ? 180 : 0;
        if (rotation_deg_ == normalized) {
            return;
        }
        rotation_deg_ = normalized;
        emit rotationDegChanged();
    }

    Q_INVOKABLE void toggleRotation() { setRotationDeg(rotation_deg_ == 0 ? 180 : 0); }

    Q_INVOKABLE void toggleRecord() {
        if (!ui_client_ || ui_client_->state() != UiClient::State::Active) {
            return;
        }
        if (record_active_) {
            (void)ui_client_->stop_record();
        } else {
            (void)ui_client_->start_record();
        }
        ui_client_->poll(core::now_ns());
    }

signals:
    void videoSinkChanged();
    void statsChanged();
    void rotationDegChanged();
    void uiStateChanged();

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

        // 拷贝 Y 平面（尊重 QVideoFrame 目标 stride）。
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
        if (item.has_value() && sink_) {
            sink_->setVideoFrame(item->frame);
            if (pipeline_) {
                pipeline_->record_present_latency(item->first_pkt_mono_ns, core::now_ns());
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

    void pollUi() {
        if (!ui_client_) {
            return;
        }
        ui_client_->poll(core::now_ns());
        const bool next_ui_conn = ui_client_->state() == UiClient::State::Active;
        const bool next_rec_active = ui_client_->has_record() && ui_client_->record().active();
        const bool next_disk_warn =
            (ui_client_->has_record() && ui_client_->record().disk_warning())
            || (ui_client_->has_health() && ui_client_->health().disk_warn());
        const QString next_dir = ui_client_->has_record()
                                   ? QString::fromStdString(ui_client_->record().session_dir())
                                   : QString{};

        if (next_ui_conn != ui_connected_ || next_rec_active != record_active_
            || next_disk_warn != disk_warning_ || next_dir != session_dir_) {
            ui_connected_ = next_ui_conn;
            record_active_ = next_rec_active;
            disk_warning_ = next_disk_warn;
            session_dir_ = next_dir;
            emit uiStateChanged();
        }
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
        emit statsChanged();
    }

    std::string video_socket_path_;
    std::string ui_socket_path_;
    bool prefer_vaapi_{true};

    QPointer<QVideoSink> sink_;
    std::unique_ptr<AsyncVideoPipeline> pipeline_;
    std::unique_ptr<UiClient> ui_client_;
    QTimer ui_timer_;
    QTimer stats_timer_;

    std::mutex pending_mutex_;
    std::optional<PendingPresentation> pending_frame_;
    bool present_scheduled_{false};

    bool video_connected_{false};
    bool ui_connected_{false};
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
    bool record_active_{false};
    bool disk_warning_{false};
    QString session_dir_;
};

} // namespace terminal::ui::video
