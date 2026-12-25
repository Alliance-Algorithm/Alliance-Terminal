# 严格单向依赖（CMake 强制）：
# terminal_ipc ← terminal_core ← terminal_log / terminal_config / terminal_ipc_client / terminal_mqtt / terminal_video / terminal_record / terminal_uilink ← terminal_node

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBZSTD REQUIRED IMPORTED_TARGET GLOBAL libzstd)
pkg_check_modules(FFMPEG_MEDIA REQUIRED IMPORTED_TARGET GLOBAL libavformat libavcodec libavutil)

add_library(terminal_core INTERFACE)
target_include_directories(terminal_core INTERFACE ${PROJECT_SOURCE_DIR}/src)
target_compile_features(terminal_core INTERFACE cxx_std_20)
target_link_libraries(terminal_core INTERFACE terminal_ipc)

add_library(terminal_ipc_client INTERFACE)
target_include_directories(terminal_ipc_client INTERFACE ${PROJECT_SOURCE_DIR}/src)
target_compile_features(terminal_ipc_client INTERFACE cxx_std_20)
target_link_libraries(terminal_ipc_client INTERFACE terminal_core terminal_ipc)

find_package(spdlog REQUIRED)
add_library(terminal_log INTERFACE)
target_compile_features(terminal_log INTERFACE cxx_std_20)
target_link_libraries(terminal_log INTERFACE terminal_core spdlog::spdlog)

find_package(tomlplusplus CONFIG REQUIRED)
add_library(terminal_config INTERFACE)
target_compile_features(terminal_config INTERFACE cxx_std_20)
target_link_libraries(terminal_config INTERFACE terminal_core tomlplusplus::tomlplusplus)

find_package(eclipse-paho-mqtt-c CONFIG REQUIRED)
add_library(terminal_mqtt INTERFACE)
target_compile_features(terminal_mqtt INTERFACE cxx_std_20)
target_link_libraries(terminal_mqtt INTERFACE terminal_core eclipse-paho-mqtt-c::paho-mqtt3a)

add_library(terminal_video INTERFACE)
target_compile_features(terminal_video INTERFACE cxx_std_20)
target_link_libraries(terminal_video INTERFACE terminal_core terminal_log)

add_library(terminal_record INTERFACE)
target_compile_features(terminal_record INTERFACE cxx_std_20)
target_link_libraries(
    terminal_record
    INTERFACE terminal_core
              terminal_log
              terminal_video
              rm_proto
              terminal_proto
              PkgConfig::LIBZSTD
              PkgConfig::FFMPEG_MEDIA
)

add_library(terminal_uilink INTERFACE)
target_compile_features(terminal_uilink INTERFACE cxx_std_20)
target_link_libraries(
    terminal_uilink
    INTERFACE terminal_core
              terminal_ipc
              terminal_proto
              terminal_log
)

add_subdirectory(node)

if(TERMINAL_BUILD_FRONTEND)
    add_subdirectory(client)
endif()
