find_package(GTest CONFIG REQUIRED)

include(GoogleTest)

add_executable(qft_smoke_tests smoke_test.cpp)
target_link_libraries(qft_smoke_tests PRIVATE qft_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_smoke_tests)

add_executable(qft_core_tests
    test_result.cpp
    test_decimal.cpp
    test_money.cpp
    test_time.cpp
    test_config.cpp
    test_log.cpp
)
target_link_libraries(qft_core_tests PRIVATE qft_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_core_tests)

add_executable(qft_chart_math_tests test_chart_math.cpp)
target_include_directories(qft_chart_math_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/desktop")
target_link_libraries(qft_chart_math_tests PRIVATE GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_chart_math_tests)

add_executable(qft_indicators_tests test_indicators.cpp)
target_link_libraries(qft_indicators_tests PRIVATE qft_indicators GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_indicators_tests)

add_executable(qft_engine_tests test_engine.cpp)
target_link_libraries(qft_engine_tests PRIVATE qft_engine GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_engine_tests)

add_executable(qft_storage_tests test_storage.cpp)
target_link_libraries(qft_storage_tests PRIVATE qft_storage GTest::gtest GTest::gtest_main)
# 测试要自己造带重复行的 Parquet 源文件，直接用同一套 DuckDB 导入目标，避免 ABI 混搭。
if(TARGET duckdb)
    target_link_libraries(qft_storage_tests PRIVATE duckdb)
elseif(TARGET duckdb::duckdb)
    target_link_libraries(qft_storage_tests PRIVATE duckdb::duckdb)
endif()
# 必须在 gtest_discover_tests 之前把 DuckDB DLL 放到 exe 旁边，
# 否则构建期的测试发现阶段就会因缺 DLL 失败。
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_test_duckdb_type duckdb TYPE)
    if(NOT _qft_test_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_storage_tests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_storage_tests>")
    endif()
endif()
gtest_discover_tests(qft_storage_tests)
