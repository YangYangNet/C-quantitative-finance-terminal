find_package(DuckDB CONFIG REQUIRED)

add_library(qft_storage STATIC src/lake.cpp src/import.cpp)
target_include_directories(qft_storage PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(qft_storage PUBLIC qft_core qft_market
  $<IF:$<TARGET_EXISTS:duckdb>,duckdb,duckdb_static>)
