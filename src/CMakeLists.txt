# 核心 header-only 基础库骨架（M1 充实 config / log / clock / error / paths）
add_library(terminal_core INTERFACE)
target_include_directories(terminal_core INTERFACE ${PROJECT_SOURCE_DIR}/src)
target_compile_features(terminal_core INTERFACE cxx_std_20)
target_link_libraries(terminal_core INTERFACE terminal_ipc)

add_subdirectory(node)

if(TERMINAL_BUILD_FRONTEND)
    add_subdirectory(client)
endif()
