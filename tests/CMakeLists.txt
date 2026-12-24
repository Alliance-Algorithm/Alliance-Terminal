find_package(GTest QUIET)

if(GTest_FOUND)
    add_executable(test_skeleton unit/test_skeleton.cpp)
    target_compile_features(test_skeleton PRIVATE cxx_std_20)
    target_link_libraries(test_skeleton PRIVATE terminal_core terminal_options GTest::gtest_main)
    add_test(NAME test_skeleton COMMAND test_skeleton)
else()
    message(STATUS "GTest not found; skipping unit tests")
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
                $<TARGET_FILE:terminal_client> --smoke
    )
    set_tests_properties(client_smoke PROPERTIES TIMEOUT 30 LABELS ui)
endif()
