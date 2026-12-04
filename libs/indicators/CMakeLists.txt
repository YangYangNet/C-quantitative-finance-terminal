add_library(qft_indicators STATIC
    src/moving_average.cpp
)

target_include_directories(qft_indicators PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
