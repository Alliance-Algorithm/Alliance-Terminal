find_package(Qt6 QUIET COMPONENTS Widgets Quick Qml)

if(Qt6Widgets_FOUND AND Qt6Quick_FOUND AND Qt6Qml_FOUND)
    add_executable(terminal_client main.cpp)
    target_compile_features(terminal_client PRIVATE cxx_std_20)
    target_link_libraries(
        terminal_client
        PRIVATE terminal_core
                rm_proto
                Qt6::Widgets
                Qt6::Quick
                Qt6::Qml
                terminal_options
    )
    target_compile_definitions(
        terminal_client
        PRIVATE TERMINAL_CLIENT_VERSION="${PROJECT_VERSION}"
    )
    set_target_properties(terminal_client PROPERTIES OUTPUT_NAME terminal-client)
    install(TARGETS terminal_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
    message(STATUS "Qt6 Widgets/Quick/Qml not found; skipping terminal_client (build inside dev container for full frontend)")
endif()
