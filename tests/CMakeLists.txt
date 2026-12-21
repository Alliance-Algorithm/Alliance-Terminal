find_package(GTest REQUIRED)

# 测试代码不套用生产告警策略：gtest 头文件在 -Werror 下容易误报
function(teleop_add_unit_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE teleop_ipc_client teleop_core teleop_ipc rm_proto teleop_proto GTest::gtest_main)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

teleop_add_unit_test(test_topics unit/test_topics.cpp)
teleop_add_unit_test(test_codec unit/test_codec.cpp)
teleop_add_unit_test(test_core unit/test_core.cpp)
teleop_add_unit_test(test_frame unit/test_frame.cpp)
teleop_add_unit_test(test_seqpacket unit/test_seqpacket.cpp)
teleop_add_unit_test(test_session unit/test_session.cpp)
teleop_add_unit_test(test_control_link unit/test_control_link.cpp)
teleop_add_unit_test(test_ipc_client unit/test_ipc_client.cpp)

teleop_add_unit_test(test_log unit/test_log.cpp)
target_link_libraries(test_log PRIVATE teleop_log)

teleop_add_unit_test(test_config unit/test_config.cpp)
target_link_libraries(test_config PRIVATE teleop_config)

teleop_add_unit_test(test_upstream_queue unit/test_upstream_queue.cpp)
target_link_libraries(test_upstream_queue PRIVATE teleop_mqtt)

teleop_add_unit_test(test_record unit/test_record.cpp)
target_link_libraries(test_record PRIVATE teleop_record)

teleop_add_unit_test(test_ui_server unit/test_ui_server.cpp)
target_link_libraries(test_ui_server PRIVATE teleop_uilink teleop_ipc teleop_proto rm_proto)

teleop_add_unit_test(test_ui_client unit/test_ui_client.cpp)
target_link_libraries(test_ui_client PRIVATE teleop_uilink)

teleop_add_unit_test(test_telemetry_store unit/test_telemetry_store.cpp)
target_link_libraries(test_telemetry_store PRIVATE teleop_uilink)

teleop_add_unit_test(test_dashboard_model unit/test_dashboard_model.cpp)
target_link_libraries(test_dashboard_model PRIVATE teleop_uilink)

# 公共头文件用生产告警策略（ci 下含 -Werror）单独编一遍
add_executable(test_ipc_headers unit/test_ipc_headers.cpp)
target_link_libraries(test_ipc_headers PRIVATE teleop_ipc_client teleop_core teleop_ipc teleop_options)
add_test(NAME test_ipc_headers COMMAND test_ipc_headers)

add_executable(test_core_headers unit/test_core_headers.cpp)
target_link_libraries(test_core_headers PRIVATE teleop_log teleop_config teleop_options)
add_test(NAME test_core_headers COMMAND test_core_headers)

add_executable(test_mqtt_headers unit/test_mqtt_headers.cpp)
target_link_libraries(test_mqtt_headers PRIVATE teleop_mqtt teleop_options)
add_test(NAME test_mqtt_headers COMMAND test_mqtt_headers)

add_executable(test_mqtt_client integration/test_mqtt_client.cpp)
target_link_libraries(test_mqtt_client PRIVATE teleop_mqtt GTest::gtest_main)
target_compile_options(test_mqtt_client PRIVATE -Wall -Wextra)
add_test(NAME integration_mqtt_client COMMAND test_mqtt_client)
set_tests_properties(integration_mqtt_client PROPERTIES TIMEOUT 30 LABELS integration)

if(TARGET teleop_node AND TARGET teleop_sim AND TARGET referee_sim)
    add_executable(test_end_to_end integration/test_end_to_end.cpp)
    target_link_libraries(test_end_to_end PRIVATE teleop_record GTest::gtest)
    target_compile_options(test_end_to_end PRIVATE -Wall -Wextra)
    add_test(
        NAME integration_end_to_end
        COMMAND test_end_to_end $<TARGET_FILE:teleop_node> $<TARGET_FILE:teleop_sim>
                $<TARGET_FILE:referee_sim>)
    add_dependencies(test_end_to_end teleop_node teleop_sim referee_sim)
    set_tests_properties(integration_end_to_end PROPERTIES TIMEOUT 40 LABELS integration)
else()
    message(STATUS "Skipping integration_end_to_end: missing simulator targets")
endif()

if(TARGET teleop_node AND TARGET referee_sim)
    add_executable(test_ui_link integration/test_ui_link.cpp)
    target_link_libraries(test_ui_link PRIVATE teleop_uilink teleop_ipc teleop_proto GTest::gtest)
    target_compile_options(test_ui_link PRIVATE -Wall -Wextra)
    add_test(
        NAME integration_ui_link
        COMMAND test_ui_link $<TARGET_FILE:teleop_node> $<TARGET_FILE:referee_sim>)
    add_dependencies(test_ui_link teleop_node referee_sim)
    set_tests_properties(integration_ui_link PROPERTIES TIMEOUT 40 LABELS integration)
else()
    message(STATUS "Skipping integration_ui_link: missing node or referee target")
endif()

if(TARGET teleop_node AND TARGET referee_sim)
    add_executable(test_ui_client_integration integration/test_ui_client.cpp)
    target_link_libraries(test_ui_client_integration PRIVATE teleop_uilink GTest::gtest)
    target_compile_options(test_ui_client_integration PRIVATE -Wall -Wextra)
    add_test(
        NAME integration_ui_client
        COMMAND test_ui_client_integration $<TARGET_FILE:teleop_node> $<TARGET_FILE:referee_sim>)
    add_dependencies(test_ui_client_integration teleop_node referee_sim)
    set_tests_properties(integration_ui_client PROPERTIES TIMEOUT 40 LABELS integration)
else()
    message(STATUS "Skipping integration_ui_client: missing node or referee target")
endif()

if(TARGET teleop_node AND TARGET teleop_sim)
    add_executable(test_no_rmcs integration/test_no_rmcs.cpp)
    target_link_libraries(test_no_rmcs PRIVATE teleop_record GTest::gtest)
    target_compile_options(test_no_rmcs PRIVATE -Wall -Wextra)
    add_test(
        NAME integration_no_rmcs
        COMMAND test_no_rmcs $<TARGET_FILE:teleop_node> $<TARGET_FILE:teleop_sim>)
    add_dependencies(test_no_rmcs teleop_node teleop_sim)
    set_tests_properties(integration_no_rmcs PROPERTIES TIMEOUT 30 LABELS integration)
else()
    message(STATUS "Skipping integration_no_rmcs: missing node or teleop_sim target")
endif()

if(TARGET teleop_client)
    add_test(
        NAME ui_smoke
        COMMAND
            ${CMAKE_COMMAND} -E env
            QT_QPA_PLATFORM=offscreen
            QT_QUICK_BACKEND=software
            XDG_STATE_HOME=/tmp/teleop-ui-smoke-state
            XDG_DATA_HOME=/tmp/teleop-ui-smoke-data
            $<TARGET_FILE:teleop_client> --smoke
            --ui-dir ${PROJECT_SOURCE_DIR}/src/ui/qml
            --ui-socket /tmp/teleop-ui-smoke.sock)
    set_tests_properties(ui_smoke PROPERTIES TIMEOUT 30 LABELS ui)
else()
    message(STATUS "Skipping ui_smoke: teleop_client target not built")
endif()
