# M1 阶段迁入 terminal.proto / ipc.proto / ui_link.proto / record.proto / topics.inc
add_library(terminal_proto INTERFACE)
target_include_directories(terminal_proto INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
