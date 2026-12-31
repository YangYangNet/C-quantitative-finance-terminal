add_library(qft_market STATIC src/tencent_quote.cpp)
target_include_directories(qft_market PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_market PUBLIC qft_core)
