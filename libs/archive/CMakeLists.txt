add_library(qft_archive STATIC src/archive.cpp)
target_include_directories(qft_archive PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_archive PUBLIC qft_core qft_market qft_engine qft_strategy)
