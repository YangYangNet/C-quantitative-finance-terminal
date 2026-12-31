find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)

add_library(qft_core STATIC
  src/clock.cpp
  src/config.cpp
  src/decimal.cpp
  src/log.cpp
  src/sha256.cpp
  src/types.cpp
)
target_include_directories(qft_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_core PUBLIC fmt::fmt spdlog::spdlog tomlplusplus::tomlplusplus)
