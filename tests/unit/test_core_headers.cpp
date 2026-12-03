#include "core/config.hpp"
#include "core/log.hpp"

int main() {
    const auto paths = teleop::core::default_paths();
    const auto config = teleop::core::default_config(paths);
    const auto level = teleop::core::parse_log_level(config.log.level);
    return level.has_value() ? 0 : 1;
}
