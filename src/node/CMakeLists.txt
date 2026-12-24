add_executable(terminal_node main.cpp)

target_compile_features(terminal_node PRIVATE cxx_std_20)
target_link_libraries(terminal_node PRIVATE terminal_core rm_proto terminal_options)
target_compile_definitions(
    terminal_node
    PRIVATE TERMINAL_NODE_VERSION="${PROJECT_VERSION}"
)
set_target_properties(terminal_node PROPERTIES OUTPUT_NAME terminal-node)

install(TARGETS terminal_node RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
