find_package(Qt6 QUIET COMPONENTS Quick Qml)

if(Qt6Quick_FOUND AND Qt6Qml_FOUND)
    add_executable(gui_smoke main.cpp)
    target_compile_features(gui_smoke PRIVATE cxx_std_20)
    target_link_libraries(gui_smoke PRIVATE Qt6::Quick Qt6::Qml terminal_options)
    target_compile_definitions(
        gui_smoke
        PRIVATE TERMINAL_GUI_SMOKE_QML="${CMAKE_CURRENT_SOURCE_DIR}/../gui-smoke.qml"
    )
    set_target_properties(gui_smoke PROPERTIES OUTPUT_NAME gui-smoke)
else()
    message(STATUS "Qt6 Quick/Qml not found; skipping gui_smoke")
endif()
