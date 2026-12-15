# B2b：core 与 IPC 客户端都是 header-only；B4 再加 node
add_library(teleop_core INTERFACE)
target_include_directories(teleop_core INTERFACE ${PROJECT_SOURCE_DIR}/src)
target_compile_features(teleop_core INTERFACE cxx_std_20)
target_link_libraries(teleop_core INTERFACE teleop_ipc)

add_library(teleop_ipc_client INTERFACE)
target_include_directories(teleop_ipc_client INTERFACE ${PROJECT_SOURCE_DIR}/src)
target_compile_features(teleop_ipc_client INTERFACE cxx_std_20)
target_link_libraries(teleop_ipc_client INTERFACE teleop_core teleop_ipc)

find_package(spdlog REQUIRED)
add_library(teleop_log INTERFACE)
target_compile_features(teleop_log INTERFACE cxx_std_20)
target_link_libraries(teleop_log INTERFACE teleop_core spdlog::spdlog)

find_package(tomlplusplus CONFIG REQUIRED)
add_library(teleop_config INTERFACE)
target_compile_features(teleop_config INTERFACE cxx_std_20)
target_link_libraries(teleop_config INTERFACE teleop_core tomlplusplus::tomlplusplus)

find_package(eclipse-paho-mqtt-c CONFIG REQUIRED)
add_library(teleop_mqtt INTERFACE)
target_compile_features(teleop_mqtt INTERFACE cxx_std_20)
target_link_libraries(teleop_mqtt INTERFACE teleop_core eclipse-paho-mqtt-c::paho-mqtt3a)

find_package(zstd CONFIG REQUIRED)
add_library(teleop_record INTERFACE)
target_compile_features(teleop_record INTERFACE cxx_std_20)
target_link_libraries(teleop_record INTERFACE teleop_core teleop_proto zstd::libzstd_shared)

# B4b: UI 展示链路（header-only）
add_library(teleop_uilink INTERFACE)
target_compile_features(teleop_uilink INTERFACE cxx_std_20)
target_link_libraries(
    teleop_uilink
    INTERFACE teleop_core
              teleop_ipc
              teleop_proto
              teleop_log)

# B4: add_subdirectory(node)
add_subdirectory(node)

if(TELEOP_BUILD_FRONTEND)
    add_subdirectory(app)
endif()
