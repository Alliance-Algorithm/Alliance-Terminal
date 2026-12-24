# 本地 UDS SEQPACKET 帧与会话库（v2 线格式，纯 header-only）
add_library(terminal_ipc INTERFACE)
target_include_directories(terminal_ipc INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(terminal_ipc SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_features(terminal_ipc INTERFACE cxx_std_20)
