add_executable(teleop_sim main.cpp)
target_link_libraries(teleop_sim PRIVATE teleop_ipc rm_proto teleop_options)
set_target_properties(teleop_sim PROPERTIES OUTPUT_NAME teleop-sim)
install(TARGETS teleop_sim RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
