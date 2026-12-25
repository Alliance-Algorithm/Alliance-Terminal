find_package(Qt6 QUIET COMPONENTS Widgets Quick Qml Multimedia QuickControls2)

if(Qt6Widgets_FOUND AND Qt6Quick_FOUND AND Qt6Qml_FOUND AND Qt6Multimedia_FOUND)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)

    add_executable(
        terminal_client
        main.cpp
        ../ui/video/video_surface_controller.hpp
        qml/resources.qrc
    )
    target_compile_features(terminal_client PRIVATE cxx_std_20)
    target_link_libraries(
        terminal_client
        PRIVATE terminal_core
                terminal_config
                terminal_video
                terminal_uilink
                rm_proto
                terminal_proto
                PkgConfig::FFMPEG_MEDIA
                Qt6::Widgets
                Qt6::Quick
                Qt6::Qml
                Qt6::Multimedia
                terminal_options
    )
    if(Qt6QuickControls2_FOUND)
        target_link_libraries(terminal_client PRIVATE Qt6::QuickControls2)
    endif()
    target_compile_definitions(
        terminal_client
        PRIVATE TERMINAL_CLIENT_VERSION="${PROJECT_VERSION}"
    )
    set_target_properties(terminal_client PROPERTIES OUTPUT_NAME terminal-client)
    install(TARGETS terminal_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
    message(STATUS "Qt6 Widgets/Quick/Qml/Multimedia not found; skipping terminal_client (build inside dev container for full frontend)")
endif()
