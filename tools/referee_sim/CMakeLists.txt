# Paho 用发行版包；24.04 自带 1.3.13，CMake config 由 libpaho-mqtt-dev 提供。
find_package(eclipse-paho-mqtt-c CONFIG QUIET)
if(NOT TARGET eclipse-paho-mqtt-c::paho-mqtt3a)
    message(FATAL_ERROR "referee_sim 需要 Paho MQTT C 开发包：sudo apt install libpaho-mqtt-dev")
endif()

add_executable(referee_sim main.cpp)
target_link_libraries(
    referee_sim
    PRIVATE rm_proto teleop_options eclipse-paho-mqtt-c::paho-mqtt3a)
set_target_properties(referee_sim PROPERTIES OUTPUT_NAME referee-sim)
install(TARGETS referee_sim RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
