find_package(Threads REQUIRED)
find_package(eclipse-paho-mqtt-c CONFIG REQUIRED)

add_executable(referee_sim main.cpp)
set_target_properties(referee_sim PROPERTIES OUTPUT_NAME referee-sim)
target_compile_features(referee_sim PRIVATE cxx_std_20)
target_link_libraries(
    referee_sim
    PRIVATE terminal_options
            rm_proto
            terminal_proto
            Threads::Threads
            eclipse-paho-mqtt-c::paho-mqtt3a
)
