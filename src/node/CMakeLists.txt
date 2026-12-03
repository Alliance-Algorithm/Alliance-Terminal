add_executable(teleop_node main.cpp)
target_link_libraries(
    teleop_node
    PRIVATE teleop_ipc_client
            teleop_mqtt
            teleop_record
            teleop_uilink
            teleop_config
            teleop_log
            teleop_proto
            rm_proto
            teleop_options)
target_compile_definitions(teleop_node PRIVATE TELEOP_NODE_VERSION="${PROJECT_VERSION}")
set_target_properties(teleop_node PROPERTIES OUTPUT_NAME teleop-node)
install(TARGETS teleop_node RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
