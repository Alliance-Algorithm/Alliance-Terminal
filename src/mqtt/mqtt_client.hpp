#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <MQTTAsync.h>

#include "core/clock.hpp"
#include "core/error.hpp"

namespace terminal::mqtt {

inline constexpr std::size_t kTopicCount = 32;
inline constexpr std::size_t kMaxMqttPayloadBytes = 64 * 1024;

using TopicNames = std::array<std::string, kTopicCount + 1>;

struct Subscription {
    std::uint32_t topic_id{0};
    std::uint8_t qos{0};
};

struct ClientConfig {
    std::string broker{"tcp://192.168.12.1:3333"};
    std::string client_id{"1"};
    int keep_alive_s{30};
    int connect_timeout_s{5};
    int max_buffered_messages{64};
    std::int64_t backoff_min_ns{100'000'000};
    std::int64_t backoff_max_ns{2'000'000'000};
    core::NowFn now_ns{&core::now_ns};
};

enum class State : std::uint8_t {
    Idle,
    Connecting,
    Connected,
    Disconnecting,
    WaitRetry,
};

struct Stats {
    std::uint64_t connects{0};
    std::uint64_t reconnects{0};
    std::uint64_t connect_failures{0};
    std::uint64_t disconnects{0};
    std::uint64_t lost{0};
    std::uint64_t retries{0};
    std::uint64_t subscribe_failures{0};
    std::uint64_t publishes{0};
    std::uint64_t publish_failures{0};
    std::uint64_t messages{0};
    std::uint64_t unknown_topics{0};
    std::uint64_t client_id_changes{0};
    std::uint64_t config_changes{0};
    int last_error{0};
    bool connected{false};
    bool subscribed{false};
};

// 回调在 Paho 线程执行，payload 只在回调期间有效；实现必须同步拷贝。
class DownlinkSink {
public:
    virtual ~DownlinkSink() = default;

    virtual void on_mqtt_message(
        std::uint32_t topic_id, std::span<const std::byte> payload, std::int64_t t_recv_ns) = 0;
};

// 主循环线程拥有者：poll/publish/reconfigure 只在同一线程调用；
// Paho 回调线程只写原子状态并调用 DownlinkSink。
class MqttClient {
public:
    MqttClient(
        ClientConfig config, TopicNames topic_names, std::vector<Subscription> subscriptions,
        DownlinkSink& sink);
    ~MqttClient();

    MqttClient(const MqttClient&) = delete;
    MqttClient& operator=(const MqttClient&) = delete;
    MqttClient(MqttClient&&) = delete;
    MqttClient& operator=(MqttClient&&) = delete;

    // 推进连接、订阅、断连与句柄重建状态机。
    void poll(std::int64_t now_ns);

    // Paho 异步发送内部会复制 payload；返回 false 表示未连接或调用失败。
    bool publish(std::uint32_t topic_id, std::span<const std::byte> payload, int qos);

    // 运行期热修改 broker 与/或 client_id：安全断开并后台退役旧句柄后以新参数重连。
    // 若上一轮退役/断连尚未结束，返回 WouldBlock。
    core::Result<void> reconfigure(std::string broker, std::string client_id, std::int64_t now_ns);

    core::Result<void> set_client_id(std::string client_id, std::int64_t now_ns) {
        return reconfigure(desired_broker_, std::move(client_id), now_ns);
    }

    [[nodiscard]] bool connected() const noexcept {
        return connected_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool ready() const noexcept {
        return connected_.load(std::memory_order_acquire)
            && subscribed_.load(std::memory_order_acquire);
    }

    [[nodiscard]] State state() const noexcept { return state_; }

    [[nodiscard]] std::string_view broker() const noexcept { return desired_broker_; }

    [[nodiscard]] std::string_view client_id() const noexcept { return desired_client_id_; }

    // 每次创建或退役 Paho 句柄递增，供外部确认旧连接已退役。
    [[nodiscard]] std::uint64_t generation() const noexcept {
        return generation_.load(std::memory_order_acquire);
    }

    // 旧 Paho 句柄是否仍在后台销毁。
    [[nodiscard]] bool retiring() const noexcept { return retire_in_progress_; }

    [[nodiscard]] bool busy() const noexcept {
        return retire_in_progress_ || pending_recreate_ || state_ == State::Disconnecting;
    }

    [[nodiscard]] Stats stats() const;

    [[nodiscard]] std::int64_t next_wakeup_ns() const;

private:
    struct CallbackContext {
        MqttClient* self;
        std::uint64_t generation;
    };

    static void on_connection_lost(void* context, char* cause);
    static int on_message_arrived(
        void* context, char* topic_name, int topic_len, MQTTAsync_message* message);
    static void on_connect_success(void* context, MQTTAsync_successData* response);
    static void on_connect_failure(void* context, MQTTAsync_failureData* response);
    static void on_disconnect_success(void* context, MQTTAsync_successData* response);
    static void on_disconnect_failure(void* context, MQTTAsync_failureData* response);
    static void on_subscribe_success(void* context, MQTTAsync_successData* response);
    static void on_subscribe_failure(void* context, MQTTAsync_failureData* response);

    [[nodiscard]] static bool context_is_current(void* context, MqttClient*& self);

    bool create_handle();
    void begin_retire_handle(bool recreate_after_retire = false);
    void finish_retire();
    void start_connect(std::int64_t now_ns);
    bool start_subscribe();
    bool subscribe_next();
    void begin_disconnect();
    void recreate_now(std::int64_t now_ns);
    void handle_lost(std::int64_t now_ns);
    void schedule_retry(std::int64_t now_ns);

    [[nodiscard]] std::uint32_t topic_id_for(std::string_view topic) const;

    ClientConfig config_{};
    TopicNames topic_names_{};
    std::vector<Subscription> subscriptions_{};
    DownlinkSink& sink_;
    core::NowFn now_fn_{&core::now_ns};

    std::vector<std::unique_ptr<CallbackContext>> contexts_{};
    CallbackContext* active_context_{nullptr};
    MQTTAsync handle_{nullptr};

    std::string desired_broker_{};
    std::string desired_client_id_{};
    State state_{State::Idle};
    std::int64_t backoff_ns_{100'000'000};
    std::int64_t next_retry_ns_{0};
    bool pending_recreate_{false};
    bool retry_after_disconnect_{false};
    bool need_subscribe_{false};
    std::size_t subscribe_index_{0};

    MQTTAsync_connectOptions connect_options_{};
    MQTTAsync_disconnectOptions disconnect_options_{};

    std::atomic<bool> shutting_down_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> subscribed_{false};
    std::atomic<bool> lost_{false};
    std::atomic<bool> connect_ok_{false};
    std::atomic<bool> connect_fail_{false};
    std::atomic<bool> disconnect_done_{false};
    std::atomic<bool> subscribe_ok_{false};
    std::atomic<bool> subscribe_fail_{false};
    std::atomic<std::uint64_t> generation_{0};

    std::jthread retire_thread_;
    std::atomic<bool> retire_done_{true};
    bool retire_in_progress_{false};
    bool recreate_after_retire_{false};

    std::atomic<std::uint64_t> connects_{0};
    std::atomic<std::uint64_t> reconnects_{0};
    std::atomic<std::uint64_t> connect_failures_{0};
    std::atomic<std::uint64_t> disconnects_{0};
    std::atomic<std::uint64_t> lost_count_{0};
    std::atomic<std::uint64_t> retries_{0};
    std::atomic<std::uint64_t> subscribe_failures_{0};
    std::atomic<std::uint64_t> publishes_{0};
    std::atomic<std::uint64_t> publish_failures_{0};
    std::atomic<std::uint64_t> messages_{0};
    std::atomic<std::uint64_t> unknown_topics_{0};
    std::atomic<std::uint64_t> client_id_changes_{0};
    std::atomic<std::uint64_t> config_changes_{0};
    std::atomic<int> last_error_{0};
};

inline MqttClient::MqttClient(
    ClientConfig config, TopicNames topic_names, std::vector<Subscription> subscriptions,
    DownlinkSink& sink)
    : config_{std::move(config)}
    , topic_names_{std::move(topic_names)}
    , subscriptions_{std::move(subscriptions)}
    , sink_{sink} {
    if (config_.now_ns == nullptr) {
        config_.now_ns = &core::now_ns;
    }
    now_fn_ = config_.now_ns;
    if (config_.keep_alive_s <= 0) {
        config_.keep_alive_s = 30;
    }
    if (config_.connect_timeout_s <= 0) {
        config_.connect_timeout_s = 5;
    }
    if (config_.max_buffered_messages <= 0) {
        config_.max_buffered_messages = 64;
    }
    if (config_.backoff_min_ns <= 0) {
        config_.backoff_min_ns = 1'000'000;
    }
    if (config_.backoff_max_ns < config_.backoff_min_ns) {
        config_.backoff_max_ns = config_.backoff_min_ns;
    }
    backoff_ns_ = config_.backoff_min_ns;
    desired_broker_ = config_.broker;
    desired_client_id_ = config_.client_id;

    subscriptions_.erase(
        std::remove_if(
            subscriptions_.begin(), subscriptions_.end(),
            [this](const Subscription& sub) {
                return sub.topic_id < 1 || sub.topic_id > kTopicCount
                    || topic_names_[sub.topic_id].empty() || sub.qos > 1;
            }),
        subscriptions_.end());
}

inline MqttClient::~MqttClient() {
    shutting_down_.store(true, std::memory_order_release);
    if (retire_thread_.joinable()) {
        retire_thread_.join();
    }
    retire_in_progress_ = false;
    if (handle_ != nullptr) {
        MQTTAsync_disconnectOptions options = MQTTAsync_disconnectOptions_initializer;
        (void)MQTTAsync_disconnect(handle_, &options);
        MQTTAsync_destroy(&handle_);
        handle_ = nullptr;
    }
}

inline void MqttClient::poll(std::int64_t now_ns) {
    if (shutting_down_.load(std::memory_order_acquire)) {
        return;
    }
    if (lost_.exchange(false, std::memory_order_acq_rel)) {
        handle_lost(now_ns);
    }

    if (retire_in_progress_) {
        if (!retire_done_.load(std::memory_order_acquire)) {
            return;
        }
        finish_retire();
        if (recreate_after_retire_) {
            recreate_after_retire_ = false;
            recreate_now(now_ns);
            return;
        }
    }

    switch (state_) {
    case State::Idle:
    case State::WaitRetry:
        if (pending_recreate_) {
            recreate_now(now_ns);
        } else if (now_ns >= next_retry_ns_) {
            start_connect(now_ns);
        }
        break;
    case State::Connecting:
        if (connect_ok_.exchange(false, std::memory_order_acq_rel)) {
            connected_.store(true, std::memory_order_release);
            subscribed_.store(false, std::memory_order_release);
            backoff_ns_ = config_.backoff_min_ns;
            const auto connects = connects_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (connects > 1) {
                reconnects_.fetch_add(1, std::memory_order_relaxed);
            }
            if (pending_recreate_) {
                begin_disconnect();
            } else {
                state_ = State::Connected;
                need_subscribe_ = true;
            }
        } else if (connect_fail_.exchange(false, std::memory_order_acq_rel)) {
            connected_.store(false, std::memory_order_release);
            connect_failures_.fetch_add(1, std::memory_order_relaxed);
            if (pending_recreate_) {
                recreate_now(now_ns);
            } else {
                state_ = State::WaitRetry;
                schedule_retry(now_ns);
            }
        }
        break;
    case State::Connected:
        if (subscribe_fail_.exchange(false, std::memory_order_acq_rel)) {
            subscribe_failures_.fetch_add(1, std::memory_order_relaxed);
            retry_after_disconnect_ = true;
            begin_disconnect();
        } else if (subscribe_ok_.exchange(false, std::memory_order_acq_rel)) {
            ++subscribe_index_;
            if (subscribe_index_ < subscriptions_.size()) {
                if (!subscribe_next()) {
                    retry_after_disconnect_ = true;
                    begin_disconnect();
                }
            } else {
                subscribed_.store(true, std::memory_order_release);
            }
        } else if (need_subscribe_) {
            need_subscribe_ = false;
            if (!start_subscribe()) {
                retry_after_disconnect_ = true;
                begin_disconnect();
            }
        }
        break;
    case State::Disconnecting:
        if (disconnect_done_.exchange(false, std::memory_order_acq_rel)) {
            if (pending_recreate_) {
                pending_recreate_ = false;
                recreate_now(now_ns);
            } else if (retry_after_disconnect_) {
                retry_after_disconnect_ = false;
                begin_retire_handle();
                state_ = State::WaitRetry;
                schedule_retry(now_ns);
            } else {
                begin_retire_handle();
                state_ = State::Idle;
            }
        }
        break;
    }
}

inline bool
    MqttClient::publish(std::uint32_t topic_id, std::span<const std::byte> payload, int qos) {
    if (!connected_.load(std::memory_order_acquire) || handle_ == nullptr) {
        publish_failures_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (topic_id < 1 || topic_id > kTopicCount || topic_names_[topic_id].empty() || qos < 0
        || qos > 1 || payload.size() > kMaxMqttPayloadBytes) {
        publish_failures_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }

    static const std::byte kEmptyPayload{0};
    MQTTAsync_message message = MQTTAsync_message_initializer;
    message.payloadlen = static_cast<int>(payload.size());
    message.payload = const_cast<void*>(
        static_cast<const void*>(payload.empty() ? &kEmptyPayload : payload.data()));
    message.qos = qos;
    message.retained = 0;

    MQTTAsync_responseOptions response = MQTTAsync_responseOptions_initializer;
    const int result =
        MQTTAsync_sendMessage(handle_, topic_names_[topic_id].c_str(), &message, &response);
    if (result != MQTTASYNC_SUCCESS) {
        last_error_.store(result, std::memory_order_relaxed);
        publish_failures_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    publishes_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

inline core::Result<void>
    MqttClient::reconfigure(std::string broker, std::string client_id, std::int64_t now_ns) {
    if (broker.empty() || broker.size() > 256 || client_id.empty() || client_id.size() > 64) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::InvalidArgument, "bad mqtt config"));
    }
    if (broker == desired_broker_ && client_id == desired_client_id_) {
        return {};
    }
    if (busy()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::WouldBlock, "mqtt reconfigure busy"));
    }

    const bool client_id_changed = client_id != desired_client_id_;
    desired_broker_ = std::move(broker);
    desired_client_id_ = std::move(client_id);
    pending_recreate_ = true;
    backoff_ns_ = config_.backoff_min_ns;
    config_changes_.fetch_add(1, std::memory_order_relaxed);
    if (client_id_changed) {
        client_id_changes_.fetch_add(1, std::memory_order_relaxed);
    }

    if (state_ == State::Connected) {
        begin_disconnect();
    } else if (state_ == State::Connecting) {
        // 连接完成或失败回调到达后立即触发断连/重建；旧句柄不可直接跨线程 destroy。
    } else if (state_ == State::Idle || state_ == State::WaitRetry) {
        recreate_now(now_ns);
    }
    return {};
}

inline Stats MqttClient::stats() const {
    Stats out{};
    out.connects = connects_.load(std::memory_order_relaxed);
    out.reconnects = reconnects_.load(std::memory_order_relaxed);
    out.connect_failures = connect_failures_.load(std::memory_order_relaxed);
    out.disconnects = disconnects_.load(std::memory_order_relaxed);
    out.lost = lost_count_.load(std::memory_order_relaxed);
    out.retries = retries_.load(std::memory_order_relaxed);
    out.subscribe_failures = subscribe_failures_.load(std::memory_order_relaxed);
    out.publishes = publishes_.load(std::memory_order_relaxed);
    out.publish_failures = publish_failures_.load(std::memory_order_relaxed);
    out.messages = messages_.load(std::memory_order_relaxed);
    out.unknown_topics = unknown_topics_.load(std::memory_order_relaxed);
    out.client_id_changes = client_id_changes_.load(std::memory_order_relaxed);
    out.config_changes = config_changes_.load(std::memory_order_relaxed);
    out.last_error = last_error_.load(std::memory_order_relaxed);
    out.connected = connected_.load(std::memory_order_acquire);
    out.subscribed = subscribed_.load(std::memory_order_acquire);
    return out;
}

inline std::int64_t MqttClient::next_wakeup_ns() const {
    const auto now = now_fn_();
    if (state_ == State::WaitRetry) {
        return std::max(now, next_retry_ns_);
    }
    return now + 1'000'000'000;
}

inline bool MqttClient::context_is_current(void* context, MqttClient*& self) {
    auto* callback_context = static_cast<CallbackContext*>(context);
    if (callback_context == nullptr || callback_context->self == nullptr) {
        return false;
    }
    self = callback_context->self;
    if (self->shutting_down_.load(std::memory_order_acquire)) {
        return false;
    }
    return callback_context->generation == self->generation_.load(std::memory_order_acquire);
}

inline void MqttClient::on_connection_lost(void* context, char* cause) {
    (void)cause;
    MqttClient* self = nullptr;
    if (!context_is_current(context, self)) {
        return;
    }
    self->connected_.store(false, std::memory_order_release);
    self->subscribed_.store(false, std::memory_order_release);
    self->lost_count_.fetch_add(1, std::memory_order_relaxed);
    self->lost_.store(true, std::memory_order_release);
}

inline int MqttClient::on_message_arrived(
    void* context, char* topic_name, int topic_len, MQTTAsync_message* message) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        if (topic_name != nullptr && message != nullptr) {
            const auto length =
                topic_len > 0 ? static_cast<std::size_t>(topic_len) : std::strlen(topic_name);
            const std::string_view topic{topic_name, length};
            const auto topic_id = self->topic_id_for(topic);
            if (topic_id != 0) {
                const auto payload_len =
                    message->payloadlen > 0 ? static_cast<std::size_t>(message->payloadlen) : 0;
                const auto* payload = static_cast<const std::byte*>(message->payload);
                self->sink_.on_mqtt_message(
                    topic_id, std::span<const std::byte>{payload, payload_len}, self->now_fn_());
                self->messages_.fetch_add(1, std::memory_order_relaxed);
            } else {
                self->unknown_topics_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    if (message != nullptr) {
        MQTTAsync_freeMessage(&message);
    }
    if (topic_name != nullptr) {
        MQTTAsync_free(topic_name);
    }
    return 1;
}

inline void MqttClient::on_connect_success(void* context, MQTTAsync_successData*) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        self->connect_ok_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::on_connect_failure(void* context, MQTTAsync_failureData* response) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        if (response != nullptr) {
            self->last_error_.store(response->code, std::memory_order_relaxed);
        }
        self->connect_fail_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::on_disconnect_success(void* context, MQTTAsync_successData*) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        self->disconnect_done_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::on_disconnect_failure(void* context, MQTTAsync_failureData* response) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        if (response != nullptr) {
            self->last_error_.store(response->code, std::memory_order_relaxed);
        }
        self->disconnect_done_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::on_subscribe_success(void* context, MQTTAsync_successData* response) {
    MqttClient* self = nullptr;
    if (!context_is_current(context, self)) {
        return;
    }

    // 逐项订阅后，Paho 的 alt.qos 为本次唯一订阅的授权 QoS。
    const int granted = response != nullptr ? response->alt.qos : -1;
    if (granted >= 0 && granted <= 2) {
        self->subscribe_ok_.store(true, std::memory_order_release);
    } else {
        self->last_error_.store(0x80, std::memory_order_relaxed);
        self->subscribe_fail_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::on_subscribe_failure(void* context, MQTTAsync_failureData* response) {
    MqttClient* self = nullptr;
    if (context_is_current(context, self)) {
        if (response != nullptr) {
            self->last_error_.store(response->code, std::memory_order_relaxed);
        }
        self->subscribe_fail_.store(true, std::memory_order_release);
    }
}

inline bool MqttClient::create_handle() {
    if (handle_ != nullptr) {
        return true;
    }
    if (desired_broker_.empty() || desired_client_id_.empty()) {
        return false;
    }

    config_.broker = desired_broker_;
    config_.client_id = desired_client_id_;

    MQTTAsync handle = nullptr;
    MQTTAsync_createOptions create_options = MQTTAsync_createOptions_initializer;
    create_options.sendWhileDisconnected = 0;
    create_options.maxBufferedMessages = config_.max_buffered_messages;
    create_options.MQTTVersion = MQTTVERSION_3_1_1;

    const int create_result = MQTTAsync_createWithOptions(
        &handle, desired_broker_.c_str(), desired_client_id_.c_str(), MQTTCLIENT_PERSISTENCE_NONE,
        nullptr, &create_options);
    if (create_result != MQTTASYNC_SUCCESS) {
        last_error_.store(create_result, std::memory_order_relaxed);
        return false;
    }

    handle_ = handle;
    const auto generation = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto context = std::make_unique<CallbackContext>(CallbackContext{this, generation});
    active_context_ = context.get();
    contexts_.push_back(std::move(context));

    const int callback_result = MQTTAsync_setCallbacks(
        handle_, active_context_, &MqttClient::on_connection_lost, &MqttClient::on_message_arrived,
        nullptr);
    if (callback_result != MQTTASYNC_SUCCESS) {
        last_error_.store(callback_result, std::memory_order_relaxed);
        active_context_ = nullptr;
        MQTTAsync_destroy(&handle_);
        handle_ = nullptr;
        if (!contexts_.empty()) {
            contexts_.pop_back();
        }
        return false;
    }
    return true;
}

inline void MqttClient::begin_retire_handle(bool recreate_after_retire) {
    if (handle_ == nullptr) {
        recreate_after_retire_ = recreate_after_retire;
        return;
    }
    if (retire_thread_.joinable()) {
        retire_thread_.join();
    }

    // 先递增 generation 令旧回调立刻失效；destroy 在后台线程执行避免阻塞主循环。
    MQTTAsync old_handle = handle_;
    handle_ = nullptr;
    generation_.fetch_add(1, std::memory_order_acq_rel);
    active_context_ = nullptr;
    connected_.store(false, std::memory_order_release);
    subscribed_.store(false, std::memory_order_release);
    connect_ok_.store(false, std::memory_order_release);
    connect_fail_.store(false, std::memory_order_release);
    disconnect_done_.store(false, std::memory_order_release);
    subscribe_ok_.store(false, std::memory_order_release);
    subscribe_fail_.store(false, std::memory_order_release);
    lost_.store(false, std::memory_order_release);
    need_subscribe_ = false;

    recreate_after_retire_ = recreate_after_retire;
    retire_done_.store(false, std::memory_order_release);
    retire_in_progress_ = true;
    retire_thread_ = std::jthread([this, old_handle]() mutable {
        MQTTAsync_destroy(&old_handle);
        retire_done_.store(true, std::memory_order_release);
    });
}

inline void MqttClient::finish_retire() {
    if (!retire_in_progress_ || !retire_done_.load(std::memory_order_acquire)) {
        return;
    }
    if (retire_thread_.joinable()) {
        retire_thread_.join();
    }
    retire_in_progress_ = false;
    // 旧句柄已完成 destroy 且当前无活跃句柄，旧 CallbackContext
    // 可安全回收，避免长期断线重连累积内存。
    if (handle_ == nullptr) {
        contexts_.clear();
    }
}

inline void MqttClient::start_connect(std::int64_t now_ns) {
    if (handle_ == nullptr && !create_handle()) {
        state_ = State::WaitRetry;
        schedule_retry(now_ns);
        return;
    }

    state_ = State::Connecting;
    connect_ok_.store(false, std::memory_order_release);
    connect_fail_.store(false, std::memory_order_release);
    subscribe_ok_.store(false, std::memory_order_release);
    subscribe_fail_.store(false, std::memory_order_release);
    subscribed_.store(false, std::memory_order_release);
    lost_.store(false, std::memory_order_release);

    connect_options_ = MQTTAsync_connectOptions_initializer;
    connect_options_.keepAliveInterval = config_.keep_alive_s;
    connect_options_.cleansession = 1;
    connect_options_.connectTimeout = config_.connect_timeout_s;
    connect_options_.automaticReconnect = 0;
    connect_options_.MQTTVersion = MQTTVERSION_3_1_1;
    connect_options_.onSuccess = &MqttClient::on_connect_success;
    connect_options_.onFailure = &MqttClient::on_connect_failure;
    connect_options_.context = active_context_;

    const int result = MQTTAsync_connect(handle_, &connect_options_);
    if (result != MQTTASYNC_SUCCESS) {
        last_error_.store(result, std::memory_order_relaxed);
        connect_failures_.fetch_add(1, std::memory_order_relaxed);
        state_ = State::WaitRetry;
        schedule_retry(now_ns);
    }
}

inline bool MqttClient::start_subscribe() {
    subscribe_index_ = 0;
    subscribe_ok_.store(false, std::memory_order_release);
    if (subscriptions_.empty()) {
        subscribed_.store(true, std::memory_order_release);
        return true;
    }
    return subscribe_next();
}

inline bool MqttClient::subscribe_next() {
    if (handle_ == nullptr) {
        return false;
    }
    if (subscribe_index_ >= subscriptions_.size()) {
        subscribed_.store(true, std::memory_order_release);
        return true;
    }

    const auto& subscription = subscriptions_[subscribe_index_];
    MQTTAsync_responseOptions response = MQTTAsync_responseOptions_initializer;
    response.onSuccess = &MqttClient::on_subscribe_success;
    response.onFailure = &MqttClient::on_subscribe_failure;
    response.context = active_context_;
    const int result = MQTTAsync_subscribe(
        handle_, topic_names_[subscription.topic_id].c_str(), subscription.qos, &response);
    if (result != MQTTASYNC_SUCCESS) {
        last_error_.store(result, std::memory_order_relaxed);
        return false;
    }
    return true;
}

inline void MqttClient::begin_disconnect() {
    if (handle_ == nullptr) {
        state_ = State::Idle;
        return;
    }
    connected_.store(false, std::memory_order_release);
    subscribed_.store(false, std::memory_order_release);
    need_subscribe_ = false;
    state_ = State::Disconnecting;
    disconnect_done_.store(false, std::memory_order_release);
    disconnects_.fetch_add(1, std::memory_order_relaxed);

    disconnect_options_ = MQTTAsync_disconnectOptions_initializer;
    disconnect_options_.timeout = 5000;
    disconnect_options_.onSuccess = &MqttClient::on_disconnect_success;
    disconnect_options_.onFailure = &MqttClient::on_disconnect_failure;
    disconnect_options_.context = active_context_;

    const int result = MQTTAsync_disconnect(handle_, &disconnect_options_);
    if (result != MQTTASYNC_SUCCESS) {
        last_error_.store(result, std::memory_order_relaxed);
        disconnect_done_.store(true, std::memory_order_release);
    }
}

inline void MqttClient::recreate_now(std::int64_t now_ns) {
    pending_recreate_ = false;
    retry_after_disconnect_ = false;
    if (retire_in_progress_) {
        recreate_after_retire_ = true;
        state_ = State::WaitRetry;
        return;
    }
    if (handle_ != nullptr) {
        begin_retire_handle(true);
        state_ = State::WaitRetry;
        next_retry_ns_ = now_ns;
        return;
    }
    if (!create_handle()) {
        state_ = State::WaitRetry;
        schedule_retry(now_ns);
        return;
    }
    state_ = State::Idle;
    start_connect(now_ns);
}

inline void MqttClient::handle_lost(std::int64_t now_ns) {
    if (state_ == State::Disconnecting || state_ == State::WaitRetry || state_ == State::Idle) {
        return;
    }
    connected_.store(false, std::memory_order_release);
    subscribed_.store(false, std::memory_order_release);
    need_subscribe_ = false;
    // 断连退役旧句柄，杜绝 Paho 内部尚未发出的旧指令在重连后补发。
    const bool recreate = pending_recreate_;
    pending_recreate_ = false;
    begin_retire_handle(recreate);
    state_ = State::WaitRetry;
    schedule_retry(now_ns);
}

inline void MqttClient::schedule_retry(std::int64_t now_ns) {
    next_retry_ns_ = now_ns + backoff_ns_;
    backoff_ns_ = std::min(config_.backoff_max_ns, backoff_ns_ * 2);
    retries_.fetch_add(1, std::memory_order_relaxed);
}

inline std::uint32_t MqttClient::topic_id_for(std::string_view topic) const {
    for (std::uint32_t id = 1; id <= kTopicCount; ++id) {
        if (topic_names_[id] == topic) {
            return id;
        }
    }
    return 0;
}

} // namespace terminal::mqtt
