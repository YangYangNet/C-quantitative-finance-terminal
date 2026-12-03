add_executable(qft_cli main.cpp)

set_target_properties(qft_cli PROPERTIES OUTPUT_NAME qft-cli)

target_link_libraries(qft_cli PRIVATE qft_core)

if(MSVC)
    target_compile_options(qft_cli PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(qft_cli PRIVATE -Wall -Wextra)
endif()
