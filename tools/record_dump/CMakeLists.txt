add_executable(record_dump main.cpp)
target_link_libraries(record_dump PRIVATE teleop_record teleop_options)
set_target_properties(record_dump PROPERTIES OUTPUT_NAME record-dump)
install(TARGETS record_dump RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
