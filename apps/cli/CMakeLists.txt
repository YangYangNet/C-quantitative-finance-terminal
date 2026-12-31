add_executable(qft-cli src/main.cpp)
target_link_libraries(qft-cli PRIVATE qft_core qft_market qft_storage qft_engine qft_strategy qft_archive)
