# M1 阶段迁入本地 UDS SEQPACKET 帧与会话库（terminal_ipc）
add_library(terminal_ipc INTERFACE)
target_include_directories(terminal_ipc INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(terminal_ipc INTERFACE cxx_std_20)
