#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "mqtt/mqtt_client.hpp"

namespace {

class NullSink final : public teleop::mqtt::DownlinkSink {
public:
    void on_mqtt_message(std::uint32_t, std::span<const std::byte>, std::int64_t) override {}
};

} // namespace

int main() {
    teleop::mqtt::TopicNames names{};
    names[2] = "CustomControl";
    teleop::mqtt::ClientConfig config{};
    NullSink sink;
    teleop::mqtt::MqttClient client{config, names, {}, sink};

    const std::array<std::byte, 1> payload{std::byte{0}};
    if (client.publish(2, std::span<const std::byte>{payload}, 0)) {
        return 1;
    }
    if (client.stats().publish_failures != 1) {
        return 2;
    }
    if (client.state() != teleop::mqtt::State::Idle) {
        return 3;
    }
    return 0;
}
