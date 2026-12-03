add_library(qft_core STATIC
    src/decimal.cpp
    src/money.cpp
    src/time.cpp
    src/log.cpp
    src/config.cpp
)

target_include_directories(qft_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(qft_core PUBLIC
    fmt::fmt
    spdlog::spdlog
    tomlplusplus::tomlplusplus
)

if(MSVC)
    target_compile_options(qft_core PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(qft_core PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(qft_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
