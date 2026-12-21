find_package(Qt6 6.4 REQUIRED COMPONENTS Quick Qml Widgets Network)

add_executable(
    teleop_client
    main.cpp
    app_paths.hpp
    service_controller.hpp
    single_instance.hpp
    tray_controller.hpp
    ../ui/app_bridge.hpp
    ../ui/dashboard_model.hpp
    ../ui/message_formatter.hpp
    ../ui/telemetry_store.hpp
    ../ui/resources.qrc)

set_target_properties(
    teleop_client
    PROPERTIES
        OUTPUT_NAME teleop-client
        AUTOMOC ON
        AUTORCC ON)

target_compile_definitions(
    teleop_client
    PRIVATE TELEOP_CLIENT_VERSION="${PROJECT_VERSION}"
            TELEOP_UI_DIR="${PROJECT_SOURCE_DIR}/src/ui/qml"
            TELEOP_SYSTEM_UI_DIR="${CMAKE_INSTALL_FULL_DATADIR}/teleop/ui")

target_link_libraries(
    teleop_client
    PRIVATE teleop_uilink
            teleop_core
            teleop_log
            teleop_proto
            rm_proto
            Qt6::Quick
            Qt6::Qml
            Qt6::Widgets
            Qt6::Network
            teleop_options)

install(TARGETS teleop_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(
    DIRECTORY ${PROJECT_SOURCE_DIR}/src/ui/qml/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/teleop/ui)
install(
    FILES ${PROJECT_SOURCE_DIR}/src/ui/icons/teleop-client.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
