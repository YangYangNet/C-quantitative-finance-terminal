add_library(qft_engine STATIC
    src/engine.cpp
    src/report.cpp
)

target_include_directories(qft_engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(qft_engine PUBLIC qft_core qft_storage qft_indicators)
