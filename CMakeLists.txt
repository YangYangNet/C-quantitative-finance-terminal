cmake_minimum_required(VERSION 3.28)
project(qft VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(QFT_BUILD_DESKTOP "Build the Qt desktop frontend" ON)
option(QFT_BUILD_TESTS "Build unit and integration tests" ON)

# Release only; warnings are errors on every translation unit.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(MSVC)
  add_compile_options(/W4 /WX /permissive- /utf-8 /EHsc /Zc:__cplusplus)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX UNICODE)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

enable_testing()

add_subdirectory(libs/core)
add_subdirectory(libs/market)
add_subdirectory(libs/storage)
add_subdirectory(libs/engine)
add_subdirectory(libs/strategy)
add_subdirectory(libs/archive)
add_subdirectory(apps/cli)
if(QFT_BUILD_DESKTOP)
  add_subdirectory(apps/desktop)
endif()
if(QFT_BUILD_TESTS)
  add_subdirectory(tests)
endif()
