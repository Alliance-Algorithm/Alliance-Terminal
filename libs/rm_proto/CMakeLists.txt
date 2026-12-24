# M1 阶段迁入官方协议 topic 注册表与编解码器（rm_proto）
add_library(rm_proto INTERFACE)
target_include_directories(rm_proto INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(rm_proto INTERFACE cxx_std_20)
target_link_libraries(rm_proto INTERFACE terminal_proto)
