add_library(qft_market STATIC
    src/binance.cpp
    src/bar_aggregator.cpp
    src/bar_writer.cpp
    src/cross_flow_validator.cpp
    src/tick_recorder.cpp
)

target_include_directories(qft_market PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(TARGET duckdb)
    set(_qft_market_duckdb duckdb)
elseif(TARGET duckdb::duckdb)
    set(_qft_market_duckdb duckdb::duckdb)
elseif(TARGET duckdb_static)
    set(_qft_market_duckdb duckdb_static)
elseif(TARGET duckdb::duckdb_static)
    set(_qft_market_duckdb duckdb::duckdb_static)
elseif(TARGET DuckDB::DuckDB)
    set(_qft_market_duckdb DuckDB::DuckDB)
else()
    message(FATAL_ERROR "DuckDB 已找到，但没有可链接的 CMake target")
endif()

# 与 qft_storage 一样：DuckDB 只在 .cpp 内部使用，PRIVATE 即可。
# BarAggregator 输出 qft::storage::BarRow（与回测/数据湖同 schema），需要 qft_storage 类型。
target_link_libraries(qft_market PUBLIC qft_core qft_storage PRIVATE ${_qft_market_duckdb})
