find_package(Protobuf 3.15 REQUIRED)

if(TARGET protobuf::protoc)
    set(_terminal_protoc protobuf::protoc)
else()
    set(_terminal_protoc ${Protobuf_PROTOC_EXECUTABLE})
endif()

set(_gen_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${_gen_dir})

set(_proto_files
    rm/terminal.proto
    ipc.proto
    ui_link.proto
    record.proto
)

set(_generated_sources)
foreach(_proto IN LISTS _proto_files)
    get_filename_component(_base ${_proto} NAME_WE)
    get_filename_component(_dir ${_proto} DIRECTORY)
    if(_dir)
        set(_rel ${_dir}/${_base})
    else()
        set(_rel ${_base})
    endif()

    set(_cc ${_gen_dir}/${_rel}.pb.cc)
    set(_hh ${_gen_dir}/${_rel}.pb.h)

    add_custom_command(
        OUTPUT ${_cc} ${_hh}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_gen_dir}
        COMMAND ${_terminal_protoc} --cpp_out=${_gen_dir} -I${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/${_proto}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${_proto} ${_terminal_protoc}
        COMMENT "protoc ${_proto}"
        VERBATIM
    )
    list(APPEND _generated_sources ${_cc})
endforeach()

add_library(terminal_proto STATIC ${_generated_sources})
add_library(terminal::proto ALIAS terminal_proto)

target_link_libraries(terminal_proto PUBLIC protobuf::libprotobuf)
# 生成代码不参与本仓库的告警策略；同时导出 proto/ 根目录供 rm_proto 包含 topics.inc
target_include_directories(terminal_proto SYSTEM PUBLIC ${_gen_dir})
target_include_directories(terminal_proto PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
