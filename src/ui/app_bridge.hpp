#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <QHostAddress>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>

#include "core/clock.hpp"
#include "core/log.hpp"
#include "rm_proto/topics.hpp"
#include "ui/dashboard_model.hpp"
#include "ui/message_formatter.hpp"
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
    Q_PROPERTY(QVariantMap dashboard READ dashboard NOTIFY snapshotChanged)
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
    Q_PROPERTY(QString localIp READ localIp CONSTANT)
    Q_PROPERTY(QStringList validClientIds READ validClientIds CONSTANT)
    Q_PROPERTY(QString runtimeMessage READ runtimeMessage WRITE setRuntimeMessage NOTIFY
                   runtimeMessageChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable NOTIFY trayAvailableChanged)
    Q_PROPERTY(bool healthWindowVisible READ healthWindowVisible WRITE setHealthWindowVisible NOTIFY
                   healthWindowVisibleChanged)
    Q_PROPERTY(bool settingsWindowVisible READ settingsWindowVisible WRITE setSettingsWindowVisible
                   NOTIFY settingsWindowVisibleChanged)
    Q_PROPERTY(bool messagesWindowVisible READ messagesWindowVisible WRITE setMessagesWindowVisible
                   NOTIFY messagesWindowVisibleChanged)
    Q_PROPERTY(bool clientIdPending READ clientIdPending NOTIFY clientIdStateChanged)
    Q_PROPERTY(QString clientIdStatus READ clientIdStatus NOTIFY clientIdStateChanged)
    Q_PROPERTY(QVariantList downlinkTopics READ downlinkTopics NOTIFY snapshotChanged)
    Q_PROPERTY(int selectedTopicId READ selectedTopicId WRITE setSelectedTopicId NOTIFY
                   selectedTopicChanged)
    Q_PROPERTY(QString selectedTopicName READ selectedTopicName NOTIFY selectedTopicChanged)
    Q_PROPERTY(QString selectedTopicMeta READ selectedTopicMeta NOTIFY selectedTopicChanged)
    Q_PROPERTY(QString selectedTopicText READ selectedTopicText NOTIFY selectedTopicChanged)
    Q_PROPERTY(QString windowMode READ windowMode WRITE setWindowMode NOTIFY windowModeChanged)

public:
    AppBridge(
        UiClientConfig client_config, QString ui_dir, QString app_version,
        QObject* parent = nullptr)
        : QObject(parent)
        , client_{std::move(client_config)}
        , socket_path_{QString::fromStdString(client_.config().socket_path)}
        , ui_dir_{std::move(ui_dir)}
        , app_version_{std::move(app_version)}
        , local_ip_{detect_local_ip()} {
        for (const auto id : kValidClientIds) {
            valid_client_ids_.append(QString::fromLatin1(id.data(), static_cast<qsizetype>(id.size())));
        }
        rebuild_snapshot();
        connect(&timer_, &QTimer::timeout, this, &AppBridge::tick);
        timer_.setInterval(16);
        timer_.setTimerType(Qt::PreciseTimer);
        timer_.start();
    }

    AppBridge(const AppBridge&) = delete;
    AppBridge& operator=(const AppBridge&) = delete;
    AppBridge(AppBridge&&) = delete;
    AppBridge& operator=(AppBridge&&) = delete;

    void attach_main_window(QWindow* window) noexcept {
        main_window_ = window;
        if (main_window_ != nullptr) {
            base_window_flags_ = main_window_->flags() & ~Qt::FramelessWindowHint;
            saved_geometry_ = main_window_->geometry();
        }
    }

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
    [[nodiscard]] QVariantMap dashboard() const { return dashboard_map_; }
    [[nodiscard]] QString clientId() const { return QString::fromStdString(effective_client_id()); }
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
    [[nodiscard]] QString localIp() const { return local_ip_; }
    [[nodiscard]] QStringList validClientIds() const { return valid_client_ids_; }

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

    [[nodiscard]] bool messagesWindowVisible() const noexcept { return messages_window_visible_; }
    void setMessagesWindowVisible(bool visible) {
        if (messages_window_visible_ == visible) {
            return;
        }
        messages_window_visible_ = visible;
        emit messagesWindowVisibleChanged();
    }

    [[nodiscard]] bool clientIdPending() const noexcept { return client_id_pending_; }
    [[nodiscard]] QString clientIdStatus() const { return client_id_status_; }

    [[nodiscard]] QVariantList downlinkTopics() const { return downlink_topics_; }
    [[nodiscard]] int selectedTopicId() const noexcept { return selected_topic_id_; }
    void setSelectedTopicId(int topic_id) {
        const auto id = static_cast<std::uint32_t>(topic_id);
        if (id < kFirstDownlinkChannel || id > kLastDownlinkChannel) {
            return;
        }
        if (selected_topic_id_ == topic_id) {
            return;
        }
        selected_topic_id_ = topic_id;
        rebuild_selected_topic();
        emit selectedTopicChanged();
    }
    [[nodiscard]] QString selectedTopicName() const { return selected_topic_name_; }
    [[nodiscard]] QString selectedTopicMeta() const { return selected_topic_meta_; }
    [[nodiscard]] QString selectedTopicText() const { return selected_topic_text_; }

    [[nodiscard]] QString windowMode() const { return window_mode_; }
    void setWindowMode(const QString& mode) {
        if (mode != QStringLiteral("windowed")
            && mode != QStringLiteral("borderless_fullscreen")) {
            return;
        }
        if (window_mode_ == mode) {
            return;
        }
        window_mode_ = mode;
        apply_window_mode();
        emit windowModeChanged();
    }

    Q_INVOKABLE void requestClientId(const QString& new_id) {
        const std::string raw = new_id.trimmed().toStdString();
        if (!parse_valid_client_id(raw).has_value()) {
            client_id_pending_ = false;
            client_id_status_ = tr("无效的 ClientID：%1").arg(new_id);
            emit clientIdStateChanged();
            return;
        }
        if (client_.state() != UiClient::State::Active) {
            client_id_pending_ = false;
            client_id_status_ = tr("未连接到通信进程，无法切换 ClientID");
            emit clientIdStateChanged();
            return;
        }
        if (raw == effective_client_id()) {
            client_id_pending_ = false;
            client_id_status_ = tr("当前已是 ClientID %1").arg(new_id);
            emit clientIdStateChanged();
            return;
        }
        const auto result = client_.set_client_id(raw);
        if (!result) {
            client_id_pending_ = false;
            const std::string_view reason = !result.error().context.empty()
                                                ? result.error().context
                                                : link::error_code_name(result.error().code);
            client_id_status_ = tr("提交失败：%1")
                                    .arg(QString::fromUtf8(
                                        reason.data(), static_cast<qsizetype>(reason.size())));
            emit clientIdStateChanged();
            return;
        }
        client_id_pending_ = true;
        pending_client_id_target_ = new_id;
        client_id_status_ = tr("正在切换到 ClientID %1...").arg(new_id);
        emit clientIdStateChanged();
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
        if (window_mode_ == QStringLiteral("borderless_fullscreen")) {
            main_window_->showFullScreen();
        } else {
            main_window_->show();
        }
        main_window_->raise();
        main_window_->requestActivate();
    }

    Q_INVOKABLE void showHealthWindow() { setHealthWindowVisible(true); }
    Q_INVOKABLE void showSettingsWindow() { setSettingsWindowVisible(true); }
    Q_INVOKABLE void showMessagesWindow() { setMessagesWindowVisible(true); }

signals:
    void snapshotChanged();
    void runtimeMessageChanged();
    void trayAvailableChanged();
    void healthWindowVisibleChanged();
    void settingsWindowVisibleChanged();
    void messagesWindowVisibleChanged();
    void clientIdStateChanged();
    void selectedTopicChanged();
    void windowModeChanged();

private:
    [[nodiscard]] static QString detect_local_ip() {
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
        if (client_.has_health() && !client_.health().client_id().empty()) {
            return client_.health().client_id();
        }
        return client_.server_info().client_id;
    }

    [[nodiscard]] static QString command_result_text(std::uint32_t code) {
        switch (static_cast<CommandResult>(code)) {
        case CommandResult::Ok: return tr("已生效");
        case CommandResult::QueueFull: return tr("指令队列已满");
        case CommandResult::NotSendable: return tr("通道不可发送");
        case CommandResult::MqttDown: return tr("MQTT 未连接");
        case CommandResult::RateLimited: return tr("请求过于频繁");
        case CommandResult::BadRequest: return tr("请求无效");
        case CommandResult::RecordError: return tr("录制切换失败");
        case CommandResult::InvalidClientId: return tr("非法 ClientID");
        case CommandResult::Internal: return tr("节点内部错误");
        }
        return tr("错误代码 %1").arg(code);
    }

    void tick() {
        const std::int64_t now_ns = core::now_ns();
        client_.poll(now_ns);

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
            tracker_.reset();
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
                tracker_.on_channel_update(id, store_.channel(id));
            }
        } else if (was_active_) {
            store_.reset();
            tracker_.reset();
            seen_updates_.fill(0);
            if (client_id_pending_) {
                client_id_pending_ = false;
                client_id_status_ = tr("通信链路断开，ClientID 切换中断");
                emit clientIdStateChanged();
            }
        }
        was_active_ = active;

        const bool mqtt_connected = active && client_.has_health() && client_.health().mqtt_connected();
        if (was_mqtt_connected_ && !mqtt_connected) {
            store_.reset();
            tracker_.reset();
            seen_updates_.fill(0);
        }
        was_mqtt_connected_ = mqtt_connected;

        tracker_.set_client_id(effective_client_id());

        const auto ack = client_.last_command_ack();
        if (ack.has_value() && ack->t_recv_ns != last_ack_t_ns_) {
            last_ack_t_ns_ = ack->t_recv_ns;
            if (client_id_pending_) {
                client_id_pending_ = false;
                if (ack->result == static_cast<std::uint32_t>(CommandResult::Ok)) {
                    client_id_status_ = tr("ClientID %1 已生效").arg(pending_client_id_target_);
                } else {
                    client_id_status_ =
                        tr("切换失败：%1").arg(command_result_text(ack->result));
                }
                emit clientIdStateChanged();
            }
        }

        const bool buffs_pruned = tracker_.prune_expired_buffs(now_ns);
        if (buffs_pruned || client_.version() != last_client_version_
            || store_.version() != last_store_version_) {
            last_client_version_ = client_.version();
            last_store_version_ = store_.version();
            rebuild_snapshot();
            emit snapshotChanged();
            emit selectedTopicChanged();
        }
    }

    [[nodiscard]] static QString opt_u32_text(const std::optional<std::uint32_t>& value) {
        return value.has_value() ? QString::number(*value) : QStringLiteral("--");
    }

    [[nodiscard]] static QVariantMap build_ring_map(const RingView& ring) {
        QVariantMap map;
        map.insert("hasData", ring.health.has_value());
        map.insert("health", ring.health.has_value() ? static_cast<int>(*ring.health) : 0);
        map.insert("healthText", opt_u32_text(ring.health));
        map.insert("maxHealth", static_cast<int>(ring.max_health));
        map.insert("ratio", ring.ratio);
        map.insert(
            "colorSide",
            ring.color_side == Side::Ally ? QStringLiteral("ally") : QStringLiteral("enemy"));
        map.insert("breathing", ring.breathing);
        map.insert("destroyed", ring.destroyed);
        return map;
    }

    [[nodiscard]] static QVariantMap build_card_map(const RobotCardView& card) {
        QVariantMap map;
        map.insert("relativeId", static_cast<int>(card.relative_id));
        map.insert("absoluteId", static_cast<int>(card.absolute_id));
        map.insert("isSelf", card.is_self);
        map.insert("hasHealth", card.health.has_value());
        map.insert("health", card.health.has_value() ? static_cast<int>(*card.health) : 0);
        map.insert("healthText", opt_u32_text(card.health));
        map.insert("maxHealth", static_cast<int>(card.max_health));
        map.insert("ratio", card.ratio);
        map.insert("lowHealth", card.low_health);
        map.insert("destroyed", card.destroyed);
        map.insert("ammoText", opt_u32_text(card.remaining_ammo));

        QVariantList buffs;
        buffs.reserve(static_cast<qsizetype>(card.buffs.size()));
        for (const auto& b : card.buffs) {
            QVariantMap bm;
            bm.insert("type", static_cast<int>(b.buff_type));
            bm.insert("level", b.buff_level);
            bm.insert("leftTime", static_cast<int>(b.buff_left_time));
            bm.insert("text", QString::fromStdString(b.text));
            buffs.append(bm);
        }
        map.insert("buffs", buffs);
        return map;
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

        const bool data_available =
            client_.state() == UiClient::State::Active && client_.has_health()
            && client_.health().mqtt_connected();
        const DashboardSnapshot snap = tracker_.build(store_, data_available);

        QVariantMap dash;
        dash.insert("isRedPerspective", snap.is_red_perspective);
        dash.insert("selfRobotId", static_cast<int>(snap.self_robot_id));
        dash.insert(
            "clientIdText",
            snap.client_id.empty() ? QStringLiteral("--") : QString::fromStdString(snap.client_id));

        QVariantList rings;
        rings.reserve(4);
        for (const auto& ring : snap.rings) {
            rings.append(build_ring_map(ring));
        }
        dash.insert("rings", rings);

        dash.insert("allyEconomyText", opt_u32_text(snap.ally_economy));
        dash.insert("enemyEconomyText", opt_u32_text(snap.enemy_economy));
        dash.insert("allyDamageText", opt_u32_text(snap.ally_damage));
        dash.insert("enemyDamageText", opt_u32_text(snap.enemy_damage));
        dash.insert("allyCpText", opt_u32_text(snap.ally_cp));
        dash.insert("enemyCpText", opt_u32_text(snap.enemy_cp));

        QVariantList ally_cards;
        ally_cards.reserve(4);
        for (const auto& card : snap.ally_cards) {
            ally_cards.append(build_card_map(card));
        }
        dash.insert("allyCards", ally_cards);

        QVariantList enemy_cards;
        enemy_cards.reserve(4);
        for (const auto& card : snap.enemy_cards) {
            enemy_cards.append(build_card_map(card));
        }
        dash.insert("enemyCards", enemy_cards);
        dashboard_map_ = dash;

        QVariantList topics;
        topics.reserve(static_cast<qsizetype>(kLastDownlinkChannel - kFirstDownlinkChannel + 1));
        for (std::uint32_t id = kFirstDownlinkChannel; id <= kLastDownlinkChannel; ++id) {
            const auto* def = rm::proto::find(id);
            const auto& slot = store_.channel(id);
            QVariantMap item;
            item.insert("id", static_cast<int>(id));
            item.insert(
                "name",
                def != nullptr
                    ? QString::fromLatin1(def->name.data(), static_cast<qsizetype>(def->name.size()))
                    : QStringLiteral("Topic_%1").arg(id));
            item.insert("hasData", slot.has_data);
            item.insert("updates", static_cast<qulonglong>(slot.updates));
            item.insert("seq", static_cast<qulonglong>(slot.seq));
            item.insert("decodeErrors", static_cast<qulonglong>(slot.decode_errors));
            topics.append(item);
        }
        downlink_topics_ = topics;
        rebuild_selected_topic();
    }

    void rebuild_selected_topic() {
        const auto id = static_cast<std::uint32_t>(selected_topic_id_);
        const auto* def = rm::proto::find(id);
        selected_topic_name_ =
            def != nullptr
                ? QString::fromLatin1(def->name.data(), static_cast<qsizetype>(def->name.size()))
                : QStringLiteral("Topic_%1").arg(id);

        const auto& slot = store_.channel(id);
        if (!slot.has_data) {
            selected_topic_meta_ = tr("无数据");
            selected_topic_text_ = tr("尚未收到 %1 数据。").arg(selected_topic_name_);
            return;
        }
        selected_topic_meta_ = tr("seq %1 · 帧数 %2 · %3 B")
                                   .arg(slot.seq)
                                   .arg(slot.updates)
                                   .arg(slot.payload_bytes);
        if (!slot.payload.has_value()) {
            selected_topic_text_ = tr("解码失败（错误次数 %1）").arg(slot.decode_errors);
            return;
        }
        selected_topic_text_ = QString::fromStdString(format_payload(*slot.payload));
    }

    void apply_window_mode() {
        if (main_window_ == nullptr) {
            return;
        }
        const bool borderless = (window_mode_ == QStringLiteral("borderless_fullscreen"));
        const bool was_visible = main_window_->isVisible();
        if (borderless) {
            if (main_window_->visibility() != QWindow::FullScreen
                && main_window_->visibility() != QWindow::Maximized) {
                saved_geometry_ = main_window_->geometry();
            }
            const Qt::WindowFlags target = base_window_flags_ | Qt::FramelessWindowHint;
            if (main_window_->flags() != target) {
                main_window_->setFlags(target);
            }
            if (was_visible) {
                main_window_->showFullScreen();
            }
        } else {
            const Qt::WindowFlags target = base_window_flags_ & ~Qt::FramelessWindowHint;
            if (main_window_->flags() != target) {
                main_window_->setFlags(target);
            }
            if (was_visible) {
                main_window_->showNormal();
                if (saved_geometry_.isValid()) {
                    main_window_->setGeometry(saved_geometry_);
                }
                main_window_->raise();
                main_window_->requestActivate();
            }
        }
    }

    UiClient client_;
    QString socket_path_;
    QString ui_dir_;
    QString app_version_;
    QString local_ip_;
    QStringList valid_client_ids_;
    QVariantMap health_map_;
    QVariantMap record_map_;
    QVariantMap dashboard_map_;
    QVariantList downlink_topics_;
    QString runtime_message_;
    QPointer<QWindow> main_window_;
    QTimer timer_;
    TelemetryStore store_;
    DashboardTracker tracker_;
    std::array<std::uint64_t, kMaxChannelCount + 1> seen_updates_{};
    std::uint64_t last_client_version_{0};
    std::uint64_t last_store_version_{0};
    std::int64_t last_ack_t_ns_{0};
    UiClient::State last_state_{UiClient::State::Disconnected};
    bool was_active_{false};
    bool was_mqtt_connected_{false};
    bool tray_available_{false};
    bool health_window_visible_{false};
    bool settings_window_visible_{false};
    bool messages_window_visible_{false};
    bool client_id_pending_{false};
    QString pending_client_id_target_;
    QString client_id_status_;
    int selected_topic_id_{static_cast<int>(kFirstDownlinkChannel)};
    QString selected_topic_name_;
    QString selected_topic_meta_;
    QString selected_topic_text_;
    QString window_mode_{QStringLiteral("windowed")};
    Qt::WindowFlags base_window_flags_{Qt::Window};
    QRect saved_geometry_;
};

} // namespace teleop::ui
