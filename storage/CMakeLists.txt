add_library(qft_storage STATIC
    src/bar_store.cpp
    src/replay_feed.cpp
)

target_include_directories(qft_storage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# vcpkg 的 DuckDB config 在不同版本里既有裸目标也有 namespaced 目标，
# 这里兼容两种，避免把 CI 的 baseline 版本和本机版本绑死到一种命名。
if(TARGET duckdb)
    set(_qft_duckdb_target duckdb)
elseif(TARGET duckdb::duckdb)
    set(_qft_duckdb_target duckdb::duckdb)
elseif(TARGET duckdb_static)
    set(_qft_duckdb_target duckdb_static)
elseif(TARGET duckdb::duckdb_static)
    set(_qft_duckdb_target duckdb::duckdb_static)
elseif(TARGET DuckDB::DuckDB)
    set(_qft_duckdb_target DuckDB::DuckDB)
else()
    message(FATAL_ERROR "DuckDB 已找到，但没有可链接的 CMake target")
endif()

target_link_libraries(qft_storage PUBLIC qft_core ${_qft_duckdb_target})
