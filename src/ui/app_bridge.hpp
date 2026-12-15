#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QWindow>

#include "core/clock.hpp"
#include "core/log.hpp"
#include "ui/telemetry_store.hpp"
#include "uilink/ui_client.hpp"

namespace teleop::ui {

// 前端与 QML 之间的唯一桥：每 16 ms 轮询 UI link，并只在快照变化时通知 QML。
class AppBridge final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString linkState READ linkState NOTIFY snapshotChanged)
    Q_PROPERTY(QString linkError READ linkError NOTIFY snapshotChanged)
    Q_PROPERTY(QVariantMap health READ health NOTIFY snapshotChanged)
    Q_PROPERTY(QVariantMap record READ record NOTIFY snapshotChanged)
    Q_PROPERTY(QString clientId READ clientId NOTIFY snapshotChanged)
    Q_PROPERTY(QString protocolRev READ protocolRev NOTIFY snapshotChanged)
    Q_PROPERTY(QString capabilitiesText READ capabilitiesText NOTIFY snapshotChanged)
    Q_PROPERTY(int downlinkChannels READ downlinkChannels NOTIFY snapshotChanged)
    Q_PROPERTY(int activeChannels READ activeChannels NOTIFY snapshotChanged)
    Q_PROPERTY(bool inMatch READ inMatch NOTIFY snapshotChanged)
    Q_PROPERTY(bool recordActive READ recordActive NOTIFY snapshotChanged)
    Q_PROPERTY(QString socketPath READ socketPath CONSTANT)
    Q_PROPERTY(QString uiDir READ uiDir CONSTANT)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString runtimeMessage READ runtimeMessage WRITE setRuntimeMessage NOTIFY
                   runtimeMessageChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool healthWindowVisible READ healthWindowVisible WRITE setHealthWindowVisible NOTIFY
                   healthWindowVisibleChanged)
    Q_PROPERTY(bool settingsWindowVisible READ settingsWindowVisible WRITE setSettingsWindowVisible
                   NOTIFY settingsWindowVisibleChanged)

public:
    AppBridge(
        UiClientConfig client_config, QString ui_dir, QString app_version,
        QObject* parent = nullptr)
        : QObject(parent)
        , client_{std::move(client_config)}
        , socket_path_{QString::fromStdString(client_.config().socket_path)}
        , ui_dir_{std::move(ui_dir)}
        , app_version_{std::move(app_version)} {
        connect(&timer_, &QTimer::timeout, this, &AppBridge::tick);
        timer_.setInterval(16);
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.start();
    }

    AppBridge(const AppBridge&) = delete;
    AppBridge& operator=(const AppBridge&) = delete;
    AppBridge(AppBridge&&) = delete;
    AppBridge& operator=(AppBridge&&) = delete;

    void attach_main_window(QWindow* window) noexcept { main_window_ = window; }

    [[nodiscard]] bool trayAvailable() const noexcept { return tray_available_; }
    void set_tray_available(bool available) {
        if (tray_available_ == available) {
            return;
        }
        tray_available_ = available;
        emit trayAvailableChanged();
    }

    [[nodiscard]] QString linkState() const {
        return QString::fromLatin1(UiClient::state_name(client_.state()));
    }
    [[nodiscard]] QString linkError() const { return QString::fromStdString(client_.last_error()); }
    [[nodiscard]] QVariantMap health() const { return health_map_; }
    [[nodiscard]] QVariantMap record() const { return record_map_; }
    [[nodiscard]] QString clientId() const {
        if (client_.has_health()) {
            return QString::fromStdString(client_.health().client_id());
        }
        return QString::fromStdString(client_.server_info().client_id);
    }
    [[nodiscard]] QString protocolRev() const {
        return QString::fromStdString(client_.server_info().protocol_rev);
    }
    [[nodiscard]] QString capabilitiesText() const {
        return QStringLiteral("0x%1").arg(
            static_cast<qulonglong>(client_.server_info().capabilities), 0, 16);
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
    [[nodiscard]] int activeChannels() const {
        int count = 0;
        for (std::uint32_t id = kFirstDownlinkChannel; id <= kLastDownlinkChannel; ++id) {
            if (store_.channel(id).has_data) {
                ++count;
            }
        }
        return count;
    }
    [[nodiscard]] bool inMatch() const noexcept { return store_.in_match(); }
    [[nodiscard]] bool recordActive() const {
        return client_.has_record() && client_.record().active();
    }
    [[nodiscard]] QString socketPath() const { return socket_path_; }
    [[nodiscard]] QString uiDir() const { return ui_dir_; }
    [[nodiscard]] QString appVersion() const { return app_version_; }

    [[nodiscard]] QString runtimeMessage() const { return runtime_message_; }
    void setRuntimeMessage(const QString& message) {
        if (runtime_message_ == message) {
            return;
        }
        runtime_message_ = message;
        emit runtimeMessageChanged();
    }

    [[nodiscard]] bool healthWindowVisible() const noexcept { return health_window_visible_; }
    void setHealthWindowVisible(bool visible) {
        if (health_window_visible_ == visible) {
            return;
        }
        health_window_visible_ = visible;
        emit healthWindowVisibleChanged();
    }

    [[nodiscard]] bool settingsWindowVisible() const noexcept { return settings_window_visible_; }
    void setSettingsWindowVisible(bool visible) {
        if (settings_window_visible_ == visible) {
            return;
        }
        settings_window_visible_ = visible;
        emit settingsWindowVisibleChanged();
    }

    Q_INVOKABLE void hideMainWindow() {
        if (main_window_ != nullptr) {
            main_window_->hide();
        }
        if (!tray_available_) {
            auto* box = new QMessageBox(
                QMessageBox::Information, tr("Alliance Terminal"),
                tr("已隐藏到后台；再次启动 teleop-client 即可唤回。"), QMessageBox::Ok, nullptr);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->setModal(false);
            box->show();
            QTimer::singleShot(3000, box, [box] { box->close(); });
        }
    }

    void showMainWindow() {
        if (main_window_ == nullptr) {
            return;
        }
        main_window_->show();
        main_window_->raise();
        main_window_->requestActivate();
    }

    Q_INVOKABLE void showHealthWindow() { setHealthWindowVisible(true); }
    Q_INVOKABLE void showSettingsWindow() { setSettingsWindowVisible(true); }

signals:
    void snapshotChanged();
    void runtimeMessageChanged();
    void trayAvailableChanged();
    void healthWindowVisibleChanged();
    void settingsWindowVisibleChanged();

private:
    void tick() {
        client_.poll(core::now_ns());

        const auto state = client_.state();
        if (state != last_state_) {
            if (state == UiClient::State::Active) {
                core::log_info(
                    core::kLogUi, "link active protocol={} client_id={} channels={}",
                    client_.server_info().protocol_rev, client_.server_info().client_id,
                    client_.server_info().channels.size());
            } else if (state == UiClient::State::Fatal) {
                core::log_error(core::kLogUi, "link fatal reason={}", client_.last_error());
            } else {
                core::log_info(
                    core::kLogUi, "link state={} reason={}", UiClient::state_name(state),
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
                    std::span<const std::byte>{data.payload.data(), data.payload.size()});
            }
        } else if (was_active_) {
            store_.reset();
            seen_updates_.fill(0);
        }
        was_active_ = active;

        if (client_.version() != last_client_version_ || store_.version() != last_store_version_) {
            last_client_version_ = client_.version();
            last_store_version_ = store_.version();
            rebuild_snapshot();
            emit snapshotChanged();
        }
    }

    void rebuild_snapshot() {
        QVariantMap health;
        if (client_.has_health()) {
            const auto& h = client_.health();
            health.insert("ipcConnected", h.ipc_connected());
            health.insert("mqttConnected", h.mqtt_connected());
            health.insert("uiQueueDepth", h.ui_queue_depth());
            health.insert("droppedTotal", static_cast<qulonglong>(h.dropped_total()));
            health.insert("mqttBlockedMs", h.mqtt_blocked_ms());
            health.insert("latencyP50Us", h.latency_p50_us());
            health.insert("latencyP99Us", h.latency_p99_us());
            health.insert("lastDataAgeMs", static_cast<qulonglong>(h.last_data_age_ms()));
            health.insert("clientId", QString::fromStdString(h.client_id()));
            health.insert("mqttReconnects", h.mqtt_reconnects());
            health.insert("ipcRxGaps", static_cast<qulonglong>(h.ipc_rx_gaps()));
            health.insert("ipcReconnects", h.ipc_reconnects());
            health.insert("recordQueueDepth", h.record_queue_depth());
            health.insert("recordDropped", static_cast<qulonglong>(h.record_dropped()));
            health.insert("uiTxDropped", static_cast<qulonglong>(h.ui_tx_dropped()));
        }
        health_map_ = health;

        QVariantMap record;
        if (client_.has_record()) {
            record.insert("active", client_.record().active());
            record.insert("sessionDir", QString::fromStdString(client_.record().session_dir()));
            record.insert("error", client_.record().error());
        }
        record_map_ = record;
    }

    UiClient client_;
    QString socket_path_;
    QString ui_dir_;
    QString app_version_;
    QVariantMap health_map_;
    QVariantMap record_map_;
    QString runtime_message_;
    QPointer<QWindow> main_window_;
    QTimer timer_;
    TelemetryStore store_;
    std::array<std::uint64_t, kMaxChannelCount + 1> seen_updates_{};
    std::uint64_t last_client_version_{0};
    std::uint64_t last_store_version_{0};
    UiClient::State last_state_{UiClient::State::Disconnected};
    bool was_active_{false};
    bool tray_available_{false};
    bool health_window_visible_{false};
    bool settings_window_visible_{false};
};

} // namespace teleop::ui
