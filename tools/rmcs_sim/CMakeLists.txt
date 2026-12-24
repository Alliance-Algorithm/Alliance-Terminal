add_executable(rmcs_sim main.cpp)
set_target_properties(rmcs_sim PROPERTIES OUTPUT_NAME rmcs-sim)
target_compile_features(rmcs_sim PRIVATE cxx_std_20)
target_link_libraries(rmcs_sim PRIVATE terminal_options terminal_ipc rm_proto terminal_proto)
