add_library(qft_storage STATIC
    src/bar_store.cpp
    src/replay_feed.cpp
    src/dataset.cpp
    src/reference_data.cpp
    src/order_store.cpp
    src/trade_store.cpp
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

# 订单审计表：SQLite 工作区，与 DuckDB 数据湖查询并存，互不替代。
# vcpkg 的 SQLite3 config 在不同版本里目标名不一致，逐个探测。
# vcpkg 的 sqlite3 port 导出 unofficial-sqlite3 config / unofficial::sqlite3::sqlite3；
# GLOBAL：测试目录要按真实目标名部署 sqlite3.dll，否则构建期 gtest 发现会 0xc0000135。
find_package(unofficial-sqlite3 CONFIG REQUIRED GLOBAL)
if(TARGET unofficial::sqlite3::sqlite3)
    set(_qft_sqlite_target unofficial::sqlite3::sqlite3)
else()
    message(FATAL_ERROR "sqlite3 已找到，但没有可链接的 CMake target")
endif()

# qft_core / qft_domain 的类型出现在公共头文件里，必须 PUBLIC；
# duckdb / sqlite3 只在 .cpp 内部使用、公共头文件不暴露其类型，PRIVATE 即可
# （静态库链接期 CMake 仍会以 LINK_ONLY 形式传递给消费者）。
target_link_libraries(qft_storage PUBLIC qft_core qft_domain
    PRIVATE ${_qft_duckdb_target} ${_qft_sqlite_target})
