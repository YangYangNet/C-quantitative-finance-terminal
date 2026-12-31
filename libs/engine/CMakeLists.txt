add_library(qft_engine STATIC src/paper_broker.cpp)
target_include_directories(qft_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_engine PUBLIC qft_core qft_market)
