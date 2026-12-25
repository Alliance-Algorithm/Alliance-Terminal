add_executable(terminal_node main.cpp)
set_target_properties(terminal_node PROPERTIES OUTPUT_NAME terminal-node)
target_compile_features(terminal_node PRIVATE cxx_std_20)
target_compile_definitions(terminal_node PRIVATE TERMINAL_NODE_VERSION="${PROJECT_VERSION}")
# 红线：terminal-node 严禁链接任何 Qt 库
target_link_libraries(
    terminal_node
    PRIVATE terminal_options
            terminal_core
            terminal_log
            terminal_config
            terminal_ipc
            terminal_ipc_client
            terminal_mqtt
            terminal_video
            terminal_record
            terminal_uilink
            rm_proto
            terminal_proto
)

install(TARGETS terminal_node RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
