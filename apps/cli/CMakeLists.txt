add_executable(qft_cli main.cpp)

set_target_properties(qft_cli PROPERTIES OUTPUT_NAME qft-cli)

target_link_libraries(qft_cli PRIVATE qft_core qft_storage qft_engine qft_market)

# vcpkg 默认链接 DuckDB 动态库；把 DLL 放到 exe 旁边，避免启动时找不到。
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_cli_duckdb_type duckdb TYPE)
    if(NOT _qft_cli_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_cli POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_cli>")
    endif()
endif()
