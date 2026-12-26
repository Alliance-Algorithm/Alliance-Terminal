# 公共头文件在生产严格告警策略（ci 含 -Werror）下完整编译（不依赖 GTest）
add_executable(test_headers unit/test_headers.cpp)
target_compile_features(test_headers PRIVATE cxx_std_20)
target_link_libraries(
    test_headers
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
            PkgConfig::FFMPEG_MEDIA
)
add_test(NAME test_headers COMMAND test_headers)

find_package(GTest QUIET)

if(GTest_FOUND)
    include_directories(${CMAKE_CURRENT_SOURCE_DIR})
    # 单元测试不套用 -Werror（避免 GTest 头文件误报）；头文件生产告警检查由 test_headers 承担
    function(terminal_add_unit_test name)
        add_executable(${name} ${ARGN})
        target_compile_features(${name} PRIVATE cxx_std_20)
        target_compile_options(${name} PRIVATE -Wall -Wextra)
        target_link_libraries(
            ${name}
            PRIVATE terminal_core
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
                    PkgConfig::FFMPEG_MEDIA
                    GTest::gtest_main
        )
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    terminal_add_unit_test(test_skeleton unit/test_skeleton.cpp)
    terminal_add_unit_test(test_proto_codec unit/test_proto_codec.cpp)
    terminal_add_unit_test(test_terminal_ipc unit/test_terminal_ipc.cpp)
    terminal_add_unit_test(test_core_config unit/test_core_config.cpp)
    terminal_add_unit_test(test_ipc_client unit/test_ipc_client.cpp)
    terminal_add_unit_test(test_upstream_queue unit/test_upstream_queue.cpp)
    terminal_add_unit_test(test_ui_link unit/test_ui_link.cpp)
    terminal_add_unit_test(test_udp_capture unit/test_udp_capture.cpp)
    target_include_directories(test_udp_capture PRIVATE ${PROJECT_SOURCE_DIR})
    terminal_add_unit_test(test_video_reassembler unit/test_video_reassembler.cpp)
    terminal_add_unit_test(test_hevc_nal unit/test_hevc_nal.cpp)
    target_include_directories(test_hevc_nal PRIVATE ${PROJECT_SOURCE_DIR})
    terminal_add_unit_test(test_video_server unit/test_video_server.cpp)
    terminal_add_unit_test(test_match_trigger unit/test_match_trigger.cpp)
    terminal_add_unit_test(test_record_mkv unit/test_record_mkv.cpp)
    target_include_directories(test_record_mkv PRIVATE ${PROJECT_SOURCE_DIR})
    terminal_add_unit_test(test_hevc_decoder unit/test_hevc_decoder.cpp)
    target_include_directories(test_hevc_decoder PRIVATE ${PROJECT_SOURCE_DIR})
    terminal_add_unit_test(test_grid_layout unit/test_grid_layout.cpp)
    terminal_add_unit_test(test_hud_layout unit/test_hud_layout.cpp)
    terminal_add_unit_test(test_telemetry_store unit/test_telemetry_store.cpp)

    find_package(Qt6 QUIET COMPONENTS Core Gui Network)
    if(Qt6Core_FOUND AND Qt6Gui_FOUND AND Qt6Network_FOUND)
        set(CMAKE_AUTOMOC ON)

        add_executable(
            test_layout_persistence
            unit/test_layout_persistence.cpp
            ${PROJECT_SOURCE_DIR}/src/ui/layout/layout_controller.hpp
        )
        target_compile_features(test_layout_persistence PRIVATE cxx_std_20)
        target_compile_options(test_layout_persistence PRIVATE -Wall -Wextra)
        target_link_libraries(
            test_layout_persistence
            PRIVATE terminal_core
                    terminal_log
                    terminal_config
                    Qt6::Core
                    GTest::gtest
        )
        add_test(NAME test_layout_persistence COMMAND test_layout_persistence)

        add_executable(
            test_single_instance
            unit/test_single_instance.cpp
            ${PROJECT_SOURCE_DIR}/src/ui/shell/single_instance.hpp
        )
        target_compile_features(test_single_instance PRIVATE cxx_std_20)
        target_compile_options(test_single_instance PRIVATE -Wall -Wextra)
        target_link_libraries(
            test_single_instance
            PRIVATE terminal_core
                    Qt6::Core
                    Qt6::Network
                    GTest::gtest
        )
        add_test(NAME test_single_instance COMMAND test_single_instance)

        if(TARGET terminal_client)
            find_package(
                Qt6
                QUIET
                COMPONENTS Widgets Quick Qml Multimedia QuickControls2
            )
            if(
                Qt6Widgets_FOUND
                AND Qt6Quick_FOUND
                AND Qt6Qml_FOUND
                AND Qt6Multimedia_FOUND
                AND Qt6QuickControls2_FOUND
            )
                set(CMAKE_AUTORCC ON)
                add_executable(
                    test_canvas_interaction
                    unit/test_canvas_interaction.cpp
                    ${PROJECT_SOURCE_DIR}/src/ui/app_controller.hpp
                    ${PROJECT_SOURCE_DIR}/src/ui/layout/layout_controller.hpp
                    ${PROJECT_SOURCE_DIR}/src/ui/shell/node_supervisor.hpp
                    ${PROJECT_SOURCE_DIR}/src/ui/video/video_surface_controller.hpp
                    ${PROJECT_SOURCE_DIR}/src/client/qml/resources.qrc
                )
                target_compile_features(test_canvas_interaction PRIVATE cxx_std_20)
                target_compile_options(test_canvas_interaction PRIVATE -Wall -Wextra)
                target_link_libraries(
                    test_canvas_interaction
                    PRIVATE terminal_core
                            terminal_log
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
                            Qt6::QuickControls2
                            Qt6::Network
                            GTest::gtest
                )
                add_test(
                    NAME test_canvas_interaction
                    COMMAND ${CMAKE_COMMAND} -E env
                            QT_QPA_PLATFORM=offscreen
                            QT_QUICK_BACKEND=software
                            $<TARGET_FILE:test_canvas_interaction>
                )
                set_tests_properties(test_canvas_interaction PROPERTIES TIMEOUT 30 LABELS ui)
            endif()
        endif()

        if(TARGET terminal_node)
            add_executable(
                test_client_autostart
                integration/test_client_autostart.cpp
                ${PROJECT_SOURCE_DIR}/src/ui/app_controller.hpp
                ${PROJECT_SOURCE_DIR}/src/ui/shell/node_supervisor.hpp
            )
            target_compile_features(test_client_autostart PRIVATE cxx_std_20)
            target_compile_options(test_client_autostart PRIVATE -Wall -Wextra)
            target_link_libraries(
                test_client_autostart
                PRIVATE terminal_core
                        terminal_log
                        terminal_config
                        terminal_uilink
                        rm_proto
                        terminal_proto
                        Qt6::Core
                        Qt6::Gui
                        Qt6::Network
                        GTest::gtest
            )
            add_test(
                NAME integration_client_autostart
                COMMAND test_client_autostart $<TARGET_FILE:terminal_node>
            )
            add_dependencies(test_client_autostart terminal_node)
            set_tests_properties(
                integration_client_autostart
                PROPERTIES TIMEOUT 30 LABELS integration
            )
        endif()
    endif()

    # 集成测试（依赖本地 mosquitto）
    add_executable(test_mqtt_client integration/test_mqtt_client.cpp)
    target_compile_features(test_mqtt_client PRIVATE cxx_std_20)
    target_compile_options(test_mqtt_client PRIVATE -Wall -Wextra)
    target_link_libraries(test_mqtt_client PRIVATE terminal_mqtt GTest::gtest_main)
    add_test(NAME integration_mqtt_client COMMAND test_mqtt_client)
    set_tests_properties(integration_mqtt_client PROPERTIES TIMEOUT 30 LABELS integration)

    if(TARGET terminal_node AND TARGET rmcs_sim AND TARGET referee_sim)
        add_executable(test_end_to_end integration/test_end_to_end.cpp)
        target_compile_features(test_end_to_end PRIVATE cxx_std_20)
        target_compile_options(test_end_to_end PRIVATE -Wall -Wextra)
        target_link_libraries(
            test_end_to_end
            PRIVATE terminal_core
                    terminal_uilink
                    terminal_proto
                    GTest::gtest
        )
        add_test(
            NAME integration_end_to_end
            COMMAND test_end_to_end
                    $<TARGET_FILE:terminal_node>
                    $<TARGET_FILE:rmcs_sim>
                    $<TARGET_FILE:referee_sim>
        )
        add_dependencies(test_end_to_end terminal_node rmcs_sim referee_sim)
        set_tests_properties(integration_end_to_end PROPERTIES TIMEOUT 40 LABELS integration)

        add_executable(test_ui_hot_config integration/test_ui_hot_config.cpp)
        target_compile_features(test_ui_hot_config PRIVATE cxx_std_20)
        target_compile_options(test_ui_hot_config PRIVATE -Wall -Wextra)
        target_link_libraries(
            test_ui_hot_config
            PRIVATE terminal_core
                    terminal_config
                    terminal_uilink
                    rm_proto
                    terminal_proto
                    GTest::gtest
        )
        add_test(
            NAME integration_ui_hot_config
            COMMAND test_ui_hot_config
                    $<TARGET_FILE:terminal_node>
                    $<TARGET_FILE:rmcs_sim>
                    $<TARGET_FILE:referee_sim>
        )
        add_dependencies(test_ui_hot_config terminal_node rmcs_sim referee_sim)
        set_tests_properties(integration_ui_hot_config PROPERTIES TIMEOUT 45 LABELS integration)
    endif()

    if(TARGET terminal_node AND TARGET video_sim AND TARGET record_dump)
        add_executable(test_video_record integration/test_video_record.cpp)
        target_compile_features(test_video_record PRIVATE cxx_std_20)
        target_compile_options(test_video_record PRIVATE -Wall -Wextra)
        target_link_libraries(
            test_video_record
            PRIVATE terminal_core
                    terminal_video
                    terminal_record
                    terminal_uilink
                    terminal_proto
                    PkgConfig::FFMPEG_MEDIA
                    GTest::gtest
        )
        add_test(
            NAME integration_video_record
            COMMAND test_video_record
                    $<TARGET_FILE:terminal_node>
                    $<TARGET_FILE:video_sim>
                    $<TARGET_FILE:record_dump>
        )
        add_dependencies(test_video_record terminal_node video_sim record_dump)
        set_tests_properties(integration_video_record PROPERTIES TIMEOUT 60 LABELS integration)
    endif()
else()
    message(STATUS "GTest not found; skipping unit and integration tests")
endif()

if(TARGET terminal_node)
    add_test(NAME node_version COMMAND $<TARGET_FILE:terminal_node> --version)
    set_tests_properties(
        node_version
        PROPERTIES PASS_REGULAR_EXPRESSION "^terminal-node ${PROJECT_VERSION}"
    )
endif()

if(TARGET terminal_client)
    add_test(
        NAME client_smoke
        COMMAND ${CMAKE_COMMAND} -E env
                QT_QPA_PLATFORM=offscreen
                QT_QUICK_BACKEND=software
                $<TARGET_FILE:terminal_client> --smoke --canvas grid
    )
    set_tests_properties(client_smoke PROPERTIES TIMEOUT 30 LABELS ui)

    add_test(
        NAME client_smoke_hud
        COMMAND ${CMAKE_COMMAND} -E env
                QT_QPA_PLATFORM=offscreen
                QT_QUICK_BACKEND=software
                $<TARGET_FILE:terminal_client> --smoke --canvas hud
    )
    set_tests_properties(client_smoke_hud PROPERTIES TIMEOUT 30 LABELS ui)
endif()
