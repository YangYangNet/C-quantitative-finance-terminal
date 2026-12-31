add_library(qft_strategy STATIC src/params.cpp src/ma_cross.cpp src/registry.cpp src/sandbox.cpp)
target_include_directories(qft_strategy PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_strategy PUBLIC qft_core qft_engine qft_market)
