#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <QHostAddress>
#include <QNetworkInterface>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QWindow>

#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/log.hpp"
#include "ui/shell/node_supervisor.hpp"
#include "ui/telemetry_store.hpp"
#include "uilink/ui_client.hpp"

namespace terminal::ui {

// 前端主控制器：每 16 ms 轮询 UiClient，维护 TelemetryStore、连接热配置、低磁盘弹窗与窗口模式。
class AppController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString linkState READ linkState NOTIFY snapshotChanged)
    Q_PROPERTY(QString linkError READ linkError NOTIFY snapshotChanged)
    Q_PROPERTY(QString runtimeMessage READ runtimeMessage WRITE setRuntimeMessage NOTIFY
                   runtimeMessageChanged)
    Q_PROPERTY(QVariantMap health READ health NOTIFY snapshotChanged)
    Q_PROPERTY(QVariantMap record READ record NOTIFY snapshotChanged)
    Q_PROPERTY(QVariantMap nodeConfig READ nodeConfig NOTIFY snapshotChanged)
    Q_PROPERTY(QString clientId READ clientId NOTIFY snapshotChanged)
    Q_PROPERTY(bool isRedPerspective READ isRedPerspective NOTIFY snapshotChanged)
    Q_PROPERTY(QStringList validClientIds READ validClientIds CONSTANT)
    Q_PROPERTY(bool inMatch READ inMatch NOTIFY snapshotChanged)
    Q_PROPERTY(int gameStage READ gameStage NOTIFY snapshotChanged)
    Q_PROPERTY(int stageCountdownSec READ stageCountdownSec NOTIFY snapshotChanged)
    Q_PROPERTY(bool recordActive READ recordActive NOTIFY snapshotChanged)
    Q_PROPERTY(bool diskWarn READ diskWarn NOTIFY snapshotChanged)
    Q_PROPERTY(bool diskStopped READ diskStopped NOTIFY snapshotChanged)
    Q_PROPERTY(quint64 diskFreeMib READ diskFreeMib NOTIFY snapshotChanged)
    Q_PROPERTY(int downlinkChannels READ downlinkChannels NOTIFY snapshotChanged)
    Q_PROPERTY(int activeChannels READ activeChannels NOTIFY snapshotChanged)
    Q_PROPERTY(QString protocolRev READ protocolRev NOTIFY snapshotChanged)
    Q_PROPERTY(QString capabilitiesText READ capabilitiesText NOTIFY snapshotChanged)
    Q_PROPERTY(QString uiSocketPath READ uiSocketPath CONSTANT)
    Q_PROPERTY(QString videoSocketPath READ videoSocketPath CONSTANT)
    Q_PROPERTY(QString modsDir READ modsDir CONSTANT)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString localIp READ localIp CONSTANT)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool configPending READ configPending NOTIFY configStateChanged)
    Q_PROPERTY(QString configStatus READ configStatus NOTIFY configStateChanged)
    Q_PROPERTY(bool configStatusError READ configStatusError NOTIFY configStateChanged)
    Q_PROPERTY(
        bool settingsOpen READ settingsOpen WRITE setSettingsOpen NOTIFY settingsStateChanged)
    Q_PROPERTY(
        QString settingsTab READ settingsTab WRITE setSettingsTab NOTIFY settingsStateChanged)
    Q_PROPERTY(QString supervisorMode READ supervisorMode NOTIFY supervisorChanged)
    Q_PROPERTY(QString supervisorLabel READ supervisorLabel NOTIFY supervisorChanged)
    Q_PROPERTY(bool supervisorCanManage READ supervisorCanManage NOTIFY supervisorChanged)
    Q_PROPERTY(QString supervisorMessage READ supervisorMessage NOTIFY supervisorChanged)

public:
    AppController(
        UiClientConfig client_config, std::string video_socket_path, std::string mods_dir,
        QString app_version, NodeSupervisor* supervisor = nullptr, QObject* parent = nullptr)
        : QObject(parent)
        , client_{std::move(client_config)}
        , supervisor_{supervisor}
        , ui_socket_path_{QString::fromStdString(client_.config().socket_path)}
        , video_socket_path_{QString::fromStdString(video_socket_path)}
        , mods_dir_{QString::fromStdString(mods_dir)}
        , app_version_{std::move(app_version)}
        , local_ip_{detect_local_ip()} {
        for (const auto id : kStandardClientIds) {
            valid_client_ids_.append(
                QString::fromLatin1(id.data(), static_cast<qsizetype>(id.size())));
        }
        if (supervisor_ != nullptr) {
            connect(
                supervisor_, &NodeSupervisor::stateChanged, this,
                &AppController::on_supervisor_changed);
        }
        rebuild_snapshot();
        connect(&timer_, &QTimer::timeout, this, &AppController::tick);
        timer_.setInterval(16);
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.start();
    }

    ~AppController() override {
        timer_.stop();
        client_.close();
    }

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;
    AppController(AppController&&) = delete;
    AppController& operator=(AppController&&) = delete;

    void attach_main_window(QWindow* window) noexcept {
        main_window_ = window;
        if (main_window_ != nullptr) {
            if (main_window_->visibility() == QWindow::Windowed && main_window_->width() >= 1024
                && main_window_->height() >= 600) {
                saved_geometry_ = main_window_->geometry();
            } else {
                saved_geometry_ = QRect(100, 100, 1200, 700);
            }
        }
    }

    void set_tray_available(bool available) {
        if (tray_available_ == available) {
            return;
        }
        tray_available_ = available;
        emit trayAvailableChanged();
    }

    [[nodiscard]] bool link_active() const noexcept {
        return client_.state() == UiClient::State::Active;
    }
    [[nodiscard]] QString linkState() const {
        return QString::fromLatin1(UiClient::state_name(client_.state()));
    }
    [[nodiscard]] QString linkError() const { return QString::fromStdString(client_.last_error()); }
    [[nodiscard]] QString runtimeMessage() const { return runtime_message_; }
    void setRuntimeMessage(const QString& message) {
        if (runtime_message_ == message) {
            return;
        }
        runtime_message_ = message;
        emit runtimeMessageChanged();
    }

    [[nodiscard]] QVariantMap health() const { return health_map_; }
    [[nodiscard]] QVariantMap record() const { return record_map_; }
    [[nodiscard]] QVariantMap nodeConfig() const { return config_map_; }
    [[nodiscard]] QString clientId() const { return QString::fromStdString(effective_client_id()); }
    [[nodiscard]] bool isRedPerspective() const { return is_red_client_id(effective_client_id()); }
    [[nodiscard]] QStringList validClientIds() const { return valid_client_ids_; }
    [[nodiscard]] bool inMatch() const noexcept { return store_.in_match(); }
    [[nodiscard]] int gameStage() const noexcept {
        const auto s = store_.game_stage();
        return s.has_value() ? static_cast<int>(*s) : -1;
    }
    [[nodiscard]] int stageCountdownSec() const noexcept {
        const auto c = store_.stage_countdown_sec();
        return c.has_value() ? static_cast<int>(*c) : -1;
    }
    [[nodiscard]] bool recordActive() const noexcept {
        return client_.has_record() && client_.record().active();
    }
    [[nodiscard]] bool diskWarn() const noexcept {
        return (client_.has_health() && client_.health().disk_warn())
            || (client_.has_record() && client_.record().disk_warning());
    }
    [[nodiscard]] bool diskStopped() const noexcept {
        return client_.has_health() && client_.health().disk_stopped();
    }
    [[nodiscard]] quint64 diskFreeMib() const noexcept {
        return client_.has_health() ? static_cast<quint64>(client_.health().disk_free_mib()) : 0U;
    }
    [[nodiscard]] int downlinkChannels() const {
        int count = 0;
        for (const auto& channel : client_.server_info().channels) {
            if (channel.downlink) {
                ++count;
            }
        }
        return count;
    }
    [[nodiscard]] int activeChannels() const noexcept { return store_.active_channels(); }
    [[nodiscard]] QString protocolRev() const {
        return QString::fromStdString(client_.server_info().protocol_rev);
    }
    [[nodiscard]] QString capabilitiesText() const {
        return QStringLiteral("0x%1").arg(
            static_cast<qulonglong>(client_.server_info().capabilities), 0, 16);
    }
    [[nodiscard]] QString uiSocketPath() const { return ui_socket_path_; }
    [[nodiscard]] QString videoSocketPath() const { return video_socket_path_; }
    [[nodiscard]] QString modsDir() const { return mods_dir_; }
    [[nodiscard]] QString appVersion() const { return app_version_; }
    [[nodiscard]] QString localIp() const { return local_ip_; }
    [[nodiscard]] bool trayAvailable() const noexcept { return tray_available_; }
    [[nodiscard]] bool configPending() const noexcept { return pending_config_corr_.has_value(); }
    [[nodiscard]] QString configStatus() const { return config_status_; }
    [[nodiscard]] bool configStatusError() const noexcept { return config_status_error_; }

    [[nodiscard]] bool settingsOpen() const noexcept { return settings_open_; }
    void setSettingsOpen(bool open) {
        if (settings_open_ == open) {
            return;
        }
        settings_open_ = open;
        emit settingsStateChanged();
    }
    [[nodiscard]] QString settingsTab() const { return settings_tab_; }
    void setSettingsTab(const QString& tab) {
        if (tab != QStringLiteral("layout") && tab != QStringLiteral("connection")
            && tab != QStringLiteral("mods")) {
            return;
        }
        if (settings_tab_ == tab) {
            return;
        }
        settings_tab_ = tab;
        emit settingsStateChanged();
    }

    [[nodiscard]] QString supervisorMode() const {
        return supervisor_ != nullptr ? supervisor_->ownership_name() : QStringLiteral("unknown");
    }
    [[nodiscard]] QString supervisorLabel() const {
        return supervisor_ != nullptr ? supervisor_->ownership_label() : tr("未知");
    }
    [[nodiscard]] bool supervisorCanManage() const noexcept {
        return supervisor_ != nullptr && supervisor_->can_manage();
    }
    [[nodiscard]] QString supervisorMessage() const {
        return supervisor_ != nullptr ? supervisor_->status_message() : QString{};
    }

    Q_INVOKABLE void openSettings(const QString& tab = QStringLiteral("layout")) {
        setSettingsTab(tab);
        setSettingsOpen(true);
        showMainWindow();
    }

    Q_INVOKABLE void closeSettings() { setSettingsOpen(false); }

    Q_INVOKABLE void toggleRecord() {
        if (client_.state() != UiClient::State::Active) {
            emit toastRequested(tr("未连接到通信进程，无法控制内录"), QStringLiteral("error"));
            return;
        }
        const bool stopping = recordActive();
        const auto res = stopping ? client_.stop_record() : client_.start_record();
        if (!res) {
            emit toastRequested(
                tr("内录命令提交失败：%1").arg(error_to_qstring(res.error())),
                QStringLiteral("error"));
            return;
        }
        pending_record_corr_ = *res;
        pending_record_stop_ = stopping;
        client_.poll(core::now_ns());
    }

    Q_INVOKABLE void requestClientId(const QString& new_id) {
        const auto& cfg = client_.config_state();
        applyNodeConfig(
            QString::fromStdString(cfg.mqtt_broker), new_id.trimmed(),
            static_cast<int>(cfg.video_udp_port), QString::fromStdString(cfg.ipc_socket_path));
    }

    Q_INVOKABLE void applyNodeConfig(
        const QString& mqtt_broker, const QString& client_id, int video_udp_port,
        const QString& ipc_socket_path) {
        if (client_.state() != UiClient::State::Active) {
            set_config_feedback(tr("未连接到通信进程，无法修改配置"), true);
            return;
        }
        if (pending_config_corr_.has_value()) {
            set_config_feedback(tr("上一条配置修改仍在生效中，请稍候"), true);
            return;
        }

        const std::string broker_s = mqtt_broker.trimmed().toStdString();
        const std::string cid_s = client_id.trimmed().toStdString();
        const std::string uds_s = ipc_socket_path.trimmed().toStdString();

        if (!core::valid_mqtt_broker(broker_s)) {
            set_config_feedback(
                tr("MQTT 地址无效（需以 tcp://、ssl://、ws:// 或 wss:// 开头）"), true);
            return;
        }
        if (!core::valid_client_id(cid_s)) {
            set_config_feedback(
                tr("无效的 ClientID（仅允许 1–20 位字母/数字/下划线/连字符）"), true);
            return;
        }
        if (video_udp_port < 1 || video_udp_port > 65535
            || !core::valid_udp_port(static_cast<std::uint32_t>(video_udp_port))) {
            set_config_feedback(tr("图传 UDP 端口无效（需在 1–65535 之间）"), true);
            return;
        }
        if (!core::valid_socket_path(uds_s)) {
            set_config_feedback(tr("本地 RMCS UDS 路径无效或过长"), true);
            return;
        }

        const auto& current = client_.config_state();
        ConfigPatch patch{};
        if (broker_s != current.mqtt_broker) {
            patch.mqtt_broker = broker_s;
        }
        if (cid_s != current.client_id) {
            patch.client_id = cid_s;
        }
        const auto port_u32 = static_cast<std::uint32_t>(video_udp_port);
        if (port_u32 != current.video_udp_port) {
            patch.video_udp_port = port_u32;
        }
        if (uds_s != current.ipc_socket_path) {
            patch.ipc_socket_path = uds_s;
        }
        if (patch.empty()) {
            set_config_feedback(tr("连接参数未发生变化"), false);
            return;
        }

        const auto result = client_.update_config(patch);
        if (!result) {
            set_config_feedback(tr("提交配置失败：%1").arg(error_to_qstring(result.error())), true);
            return;
        }
        pending_config_corr_ = *result;
        set_config_feedback(tr("正在保存配置并重连…"), false);
        client_.poll(core::now_ns());
    }

    Q_INVOKABLE void requestCloseMainWindow() { emit closeWindowRequested(); }

    Q_INVOKABLE void hideMainWindow() {
        if (main_window_ != nullptr) {
            main_window_->hide();
        }
    }

    Q_INVOKABLE void showMainWindow() {
        if (main_window_ == nullptr) {
            return;
        }
        if (borderless_fullscreen_) {
            main_window_->showFullScreen();
        } else {
            main_window_->show();
        }
        main_window_->raise();
        main_window_->requestActivate();
    }

    void apply_window_mode(const QString& mode) {
        const bool next_borderless = (mode == QStringLiteral("borderless_fullscreen"));
        if (main_window_ == nullptr) {
            borderless_fullscreen_ = next_borderless;
            return;
        }
        const bool currently_fullscreen = (main_window_->visibility() == QWindow::FullScreen);
        if (borderless_fullscreen_ == next_borderless && currently_fullscreen == next_borderless) {
            return;
        }

        const bool was_visible = main_window_->isVisible();
        if (next_borderless) {
            // 仅在自由窗口态下记录恢复几何，避免把全屏或最大化尺寸覆盖进来。
            if (main_window_->visibility() == QWindow::Windowed
                && main_window_->width() >= main_window_->minimumWidth()
                && main_window_->height() >= main_window_->minimumHeight()) {
                saved_geometry_ = main_window_->geometry();
            }
            borderless_fullscreen_ = true;
            if (was_visible) {
                // Linux X11/Wayland 合成器下 showFullScreen() 原生即无边框全屏；
                // 不在可见窗口上修改 Qt::FramelessWindowHint，防止窗口重建或退出全屏卡死。
                main_window_->showFullScreen();
            }
        } else {
            borderless_fullscreen_ = false;
            if (was_visible) {
                const QSize target_size =
                    saved_geometry_.isValid()
                            && saved_geometry_.width() >= main_window_->minimumWidth()
                            && saved_geometry_.height() >= main_window_->minimumHeight()
                        ? saved_geometry_.size()
                        : QSize(1200, 700);
                main_window_->showNormal();
                main_window_->resize(target_size);
                main_window_->raise();
                main_window_->requestActivate();

                // X11/Wayland 合成器（如 Mutter）退出全屏后可能异步回推扣除标题栏高度后的尺寸；
                // 在窗口切回 Windowed 时以及短延迟后补设 resize，确保稳定恢复至全屏前尺寸。
                const QPointer<QWindow> win = main_window_;
                auto apply_restore = [this, win, target_size]() {
                    if (win == nullptr || borderless_fullscreen_) {
                        return;
                    }
                    if (win->visibility() == QWindow::FullScreen) {
                        win->showNormal();
                    }
                    if (win->size() != target_size) {
                        win->resize(target_size);
                    }
                };
                QTimer::singleShot(60, this, apply_restore);
                QTimer::singleShot(160, this, apply_restore);
                QTimer::singleShot(260, this, apply_restore);
            }
        }
    }

signals:
    void snapshotChanged();
    void runtimeMessageChanged();
    void trayAvailableChanged();
    void configStateChanged();
    void settingsStateChanged();
    void supervisorChanged();
    void linkBecameActive();
    void diskAlertRaised(bool stopped, quint64 freeMib);
    void toastRequested(const QString& message, const QString& tone);
    void closeWindowRequested();

private:
    static QString error_to_qstring(const core::Error& err) {
        const std::string_view text =
            !err.context.empty() ? err.context : core::error_code_name(err.code);
        return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
    }

    static QString command_result_text(std::uint32_t code) {
        switch (static_cast<CommandResult>(code)) {
        case CommandResult::Ok: return tr("已生效");
        case CommandResult::QueueFull: return tr("指令队列已满");
        case CommandResult::NotSendable: return tr("通道不可发送");
        case CommandResult::MqttDown: return tr("MQTT 未连接");
        case CommandResult::RateLimited: return tr("请求过于频繁");
        case CommandResult::BadRequest: return tr("请求无效");
        case CommandResult::RecordError: return tr("录制切换失败");
        case CommandResult::InvalidConfig: return tr("配置参数校验失败");
        case CommandResult::Busy: return tr("节点正忙，请稍后重试");
        case CommandResult::Internal: return tr("节点内部错误");
        }
        return tr("错误代码 %1").arg(code);
    }

    static QString detect_local_ip() {
        const auto interfaces = QNetworkInterface::allInterfaces();
        for (const auto& iface : interfaces) {
            const auto flags = iface.flags();
            if (!flags.testFlag(QNetworkInterface::IsUp)
                || !flags.testFlag(QNetworkInterface::IsRunning)
                || flags.testFlag(QNetworkInterface::IsLoopBack)) {
                continue;
            }
            for (const auto& entry : iface.addressEntries()) {
                const auto ip = entry.ip();
                if (ip.protocol() == QAbstractSocket::IPv4Protocol) {
                    return ip.toString();
                }
            }
        }
        return QStringLiteral("--");
    }

    [[nodiscard]] std::string effective_client_id() const {
        if (!client_.config_state().client_id.empty()) {
            return client_.config_state().client_id;
        }
        if (client_.has_health() && !client_.health().client_id().empty()) {
            return client_.health().client_id();
        }
        return "1";
    }

    void set_config_feedback(QString status, bool is_error) {
        config_status_ = std::move(status);
        config_status_error_ = is_error;
        emit configStateChanged();
    }

    void on_supervisor_changed() {
        if (supervisor_ != nullptr && !supervisor_->status_message().isEmpty() && !link_active()) {
            setRuntimeMessage(supervisor_->status_message());
        }
        emit supervisorChanged();
    }

    void tick() {
        const std::int64_t now_ns = core::now_ns();
        client_.poll(now_ns);

        const auto state = client_.state();
        if (state != last_state_) {
            if (state == UiClient::State::Active) {
                core::log_info(
                    core::kLogUi, "ui link active protocol={} client_id={} channels={}",
                    client_.server_info().protocol_rev, client_.config_state().client_id,
                    client_.server_info().channels.size());
                if (supervisor_ != nullptr) {
                    supervisor_->on_link_active();
                }
                emit linkBecameActive();
            } else if (state == UiClient::State::Fatal) {
                core::log_error(core::kLogUi, "ui link fatal reason={}", client_.last_error());
            } else {
                core::log_info(
                    core::kLogUi, "ui link state={} reason={}", UiClient::state_name(state),
                    client_.last_error());
            }
            last_state_ = state;
        }
        if (state == UiClient::State::Active && !runtime_message_.isEmpty()) {
            setRuntimeMessage({});
        }

        const bool active = state == UiClient::State::Active;
        if (active && !was_active_) {
            store_.reset();
            seen_updates_.fill(0);
        }
        if (active) {
            for (std::uint32_t id = kFirstDownlinkChannel; id <= kLastDownlinkChannel; ++id) {
                const auto& data = client_.data(id);
                if (data.updates == seen_updates_[id]) {
                    continue;
                }
                seen_updates_[id] = data.updates;
                store_.update(
                    id, data.seq, data.t_recv_ns, data.drops_since_last,
                    std::span<const std::byte>{data.payload.data(), data.payload_bytes});
            }
        } else if (was_active_) {
            store_.reset();
            seen_updates_.fill(0);
            if (pending_config_corr_.has_value()) {
                pending_config_corr_.reset();
                set_config_feedback(tr("通信链路断开，配置更新中断"), true);
            }
            pending_record_corr_.reset();
        }
        was_active_ = active;

        UiCommandAck ack{};
        while (client_.try_pop_ack(ack)) {
            if (pending_config_corr_.has_value() && ack.corr == *pending_config_corr_) {
                pending_config_corr_.reset();
                if (ack.result == static_cast<std::uint32_t>(CommandResult::Ok)) {
                    set_config_feedback(tr("配置已保存，正在重连生效"), false);
                    emit toastRequested(tr("连接配置已保存"), QStringLiteral("success"));
                } else {
                    const QString detail = command_result_text(ack.result);
                    set_config_feedback(tr("配置更新失败：%1").arg(detail), true);
                    emit toastRequested(
                        tr("配置更新失败：%1").arg(detail), QStringLiteral("error"));
                }
            } else if (pending_record_corr_.has_value() && ack.corr == *pending_record_corr_) {
                pending_record_corr_.reset();
                if (ack.result == static_cast<std::uint32_t>(CommandResult::Ok)) {
                    emit toastRequested(
                        pending_record_stop_ ? tr("已停止内录") : tr("已开始内录"),
                        QStringLiteral("success"));
                } else {
                    emit toastRequested(
                        tr("内录操作失败：%1").arg(command_result_text(ack.result)),
                        QStringLiteral("error"));
                }
            }
        }

        // 低磁盘告警边沿触发：避免每秒健康度推送反复弹窗，恢复后自动重新布防。
        const bool cur_disk_warn = diskWarn();
        const bool cur_disk_stopped = diskStopped();
        if (cur_disk_stopped && !last_disk_stopped_) {
            emit diskAlertRaised(true, diskFreeMib());
        } else if (cur_disk_warn && !last_disk_warn_ && !cur_disk_stopped) {
            emit diskAlertRaised(false, diskFreeMib());
        }
        last_disk_warn_ = cur_disk_warn;
        last_disk_stopped_ = cur_disk_stopped;

        if (client_.version() != last_client_version_ || store_.version() != last_store_version_) {
            last_client_version_ = client_.version();
            last_store_version_ = store_.version();
            rebuild_snapshot();
            emit snapshotChanged();
        }
    }

    void rebuild_snapshot() {
        QVariantMap hmap;
        if (client_.has_health()) {
            const auto& h = client_.health();
            hmap.insert(QStringLiteral("ipcConnected"), h.ipc_connected());
            hmap.insert(QStringLiteral("mqttConnected"), h.mqtt_connected());
            hmap.insert(QStringLiteral("uiQueueDepth"), h.ui_queue_depth());
            hmap.insert(QStringLiteral("droppedTotal"), static_cast<qulonglong>(h.dropped_total()));
            hmap.insert(QStringLiteral("mqttBlockedMs"), h.mqtt_blocked_ms());
            hmap.insert(QStringLiteral("latencyP50Us"), h.latency_p50_us());
            hmap.insert(QStringLiteral("latencyP99Us"), h.latency_p99_us());
            hmap.insert(
                QStringLiteral("lastDataAgeMs"), static_cast<qulonglong>(h.last_data_age_ms()));
            hmap.insert(QStringLiteral("clientId"), QString::fromStdString(h.client_id()));
            hmap.insert(QStringLiteral("mqttReconnects"), h.mqtt_reconnects());
            hmap.insert(QStringLiteral("ipcRxGaps"), static_cast<qulonglong>(h.ipc_rx_gaps()));
            hmap.insert(QStringLiteral("ipcReconnects"), h.ipc_reconnects());
            hmap.insert(QStringLiteral("recordQueueDepth"), h.record_queue_depth());
            hmap.insert(
                QStringLiteral("recordDropped"), static_cast<qulonglong>(h.record_dropped()));
            hmap.insert(QStringLiteral("uiTxDropped"), static_cast<qulonglong>(h.ui_tx_dropped()));
            hmap.insert(QStringLiteral("videoFpsX10"), h.video_fps_x10());
            hmap.insert(QStringLiteral("videoBitrateKbps"), h.video_bitrate_kbps());
            hmap.insert(
                QStringLiteral("videoFramesDropped"),
                static_cast<qulonglong>(h.video_frames_dropped()));
            hmap.insert(QStringLiteral("videoLatencyP50Us"), h.video_latency_p50_us());
            hmap.insert(QStringLiteral("videoLatencyP99Us"), h.video_latency_p99_us());
            hmap.insert(QStringLiteral("diskFreeMib"), static_cast<qulonglong>(h.disk_free_mib()));
            hmap.insert(QStringLiteral("diskWarn"), h.disk_warn());
            hmap.insert(QStringLiteral("diskStopped"), h.disk_stopped());
        }
        health_map_ = std::move(hmap);

        QVariantMap rmap;
        if (client_.has_record()) {
            rmap.insert(QStringLiteral("active"), client_.record().active());
            rmap.insert(
                QStringLiteral("sessionDir"),
                QString::fromStdString(client_.record().session_dir()));
            rmap.insert(QStringLiteral("error"), client_.record().error());
            rmap.insert(QStringLiteral("diskWarning"), client_.record().disk_warning());
        }
        record_map_ = std::move(rmap);

        QVariantMap cmap;
        const auto& cfg = client_.config_state();
        cmap.insert(QStringLiteral("mqttBroker"), QString::fromStdString(cfg.mqtt_broker));
        cmap.insert(QStringLiteral("clientId"), QString::fromStdString(cfg.client_id));
        cmap.insert(QStringLiteral("videoUdpPort"), static_cast<int>(cfg.video_udp_port));
        cmap.insert(QStringLiteral("ipcSocketPath"), QString::fromStdString(cfg.ipc_socket_path));
        config_map_ = std::move(cmap);
    }

    UiClient client_;
    NodeSupervisor* supervisor_{nullptr};
    QString ui_socket_path_;
    QString video_socket_path_;
    QString mods_dir_;
    QString app_version_;
    QString local_ip_;
    QStringList valid_client_ids_;

    QVariantMap health_map_;
    QVariantMap record_map_;
    QVariantMap config_map_;
    QString runtime_message_;

    QPointer<QWindow> main_window_;
    QRect saved_geometry_{100, 100, 1200, 700};
    bool borderless_fullscreen_{false};

    QTimer timer_;
    TelemetryStore store_;
    std::array<std::uint64_t, kMaxChannelCount + 1> seen_updates_{};
    std::uint64_t last_client_version_{0};
    std::uint64_t last_store_version_{0};
    UiClient::State last_state_{UiClient::State::Disconnected};
    bool was_active_{false};

    std::optional<std::uint32_t> pending_config_corr_;
    QString config_status_;
    bool config_status_error_{false};

    std::optional<std::uint32_t> pending_record_corr_;
    bool pending_record_stop_{false};

    bool last_disk_warn_{false};
    bool last_disk_stopped_{false};
    bool tray_available_{false};
    bool settings_open_{false};
    QString settings_tab_{QStringLiteral("layout")};
};

} // namespace terminal::ui
