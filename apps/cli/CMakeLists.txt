add_executable(qft_cli main.cpp)

set_target_properties(qft_cli PROPERTIES OUTPUT_NAME qft-cli)

target_link_libraries(qft_cli PRIVATE qft_core)
