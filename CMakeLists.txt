# SPDX-FileCopyrightText: 2026 Alliance
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.25)

project(
    alliance_terminal
    VERSION 1.0.0
    DESCRIPTION "Alliance-Terminal: RoboMaster custom-terminal client and daemon"
    LANGUAGES CXX
)

include(GNUInstallDirs)
include(CTest)

# ---------------------------------------------------------------------------
# 语言与基础构建策略
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

option(TERMINAL_WERROR "将编译警告视为错误" OFF)
option(TERMINAL_BUILD_TOOLS "构建模拟器与诊断工具" ON)
option(TERMINAL_BUILD_FRONTEND "构建 Qt6 前端" ON)
option(TERMINAL_PORTABLE_RPATH "为自包含发行包启用 $ORIGIN/../lib RPATH" OFF)

if(TERMINAL_PORTABLE_RPATH)
    set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
endif()

find_program(TERMINAL_CCACHE ccache)
if(TERMINAL_CCACHE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${TERMINAL_CCACHE}")
endif()

# ---------------------------------------------------------------------------
# 公共编译选项：target_link_libraries(<target> PRIVATE terminal_options)
# ---------------------------------------------------------------------------
add_library(terminal_options INTERFACE)

target_compile_options(
    terminal_options
    INTERFACE -Wall
              -Wextra
              -Wpedantic
              -Wshadow
              -Wnon-virtual-dtor
              -Woverloaded-virtual
              -Wdouble-promotion
              -Wformat=2
)

if(TERMINAL_WERROR)
    target_compile_options(terminal_options INTERFACE -Werror)
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(terminal_options INTERFACE -march=x86-64-v2)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_link_options(-Wl,-z,relro,-z,now)
endif()

if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
endif()

# ---------------------------------------------------------------------------
# 公共头文件根目录（便于 clangd 跨 TU 推导头文件编译命令）
# ---------------------------------------------------------------------------
include_directories(
    ${PROJECT_SOURCE_DIR}/proto
    ${PROJECT_SOURCE_DIR}/libs/rm_proto/include
    ${PROJECT_SOURCE_DIR}/libs/terminal_ipc/include
    ${PROJECT_SOURCE_DIR}/src
)

# ---------------------------------------------------------------------------
# 子目录（按 M0 -> M6 里程碑逐步充实）
# ---------------------------------------------------------------------------
add_subdirectory(proto)
add_subdirectory(libs/rm_proto)
add_subdirectory(libs/terminal_ipc)
add_subdirectory(src)

if(TERMINAL_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

message(STATUS "Alliance-Terminal ${PROJECT_VERSION}")
message(STATUS "  build type     : ${CMAKE_BUILD_TYPE}")
message(STATUS "  compiler       : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  werror         : ${TERMINAL_WERROR}")
message(STATUS "  lto            : ${CMAKE_INTERPROCEDURAL_OPTIMIZATION}")
message(STATUS "  ccache         : ${TERMINAL_CCACHE}")
message(STATUS "  portable rpath : ${TERMINAL_PORTABLE_RPATH}")
message(STATUS "  tools          : ${TERMINAL_BUILD_TOOLS}")
message(STATUS "  frontend       : ${TERMINAL_BUILD_FRONTEND}")
