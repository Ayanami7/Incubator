# project root CMakeLists.txt
cmake_minimum_required(VERSION 3.22 FATAL_ERROR)
project(Incubator VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(BUILD_SHARED_LIBS OFF)

# 头文件包含保护
if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(
        FATAL_ERROR
        "In-source builds not allowed. Please make a new directory (called a build directory) and run CMake from there."
    )
endif()

# 一级目录
set(INCUBATOR_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# 二级目录
set(SRC_DIR "${INCUBATOR_ROOT_DIR}/src")
set(ASSETS_DIR "${INCUBATOR_ROOT_DIR}/assets")
set(THIRD_PARTY_DIR "${INCUBATOR_ROOT_DIR}/3rdparty")

# 每个 Ninja 构建目录独立部署应用，测试和第三方目标保留各自的输出目录。
if(CMAKE_CONFIGURATION_TYPES)
    set(INCUBATOR_RUN_DIR "${CMAKE_BINARY_DIR}/$<CONFIG>/bin")
else()
    set(INCUBATOR_RUN_DIR "${CMAKE_BINARY_DIR}/bin")
endif()

add_subdirectory(3rdparty)

include("${INCUBATOR_ROOT_DIR}/cmake/shaders.cmake")
include("${INCUBATOR_ROOT_DIR}/cmake/assets.cmake")
add_subdirectory(src)
add_subdirectory(app)

# 单元测试和示例
enable_testing()
add_subdirectory(test)
add_subdirectory(examples)
