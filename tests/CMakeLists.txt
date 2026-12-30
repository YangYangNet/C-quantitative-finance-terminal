find_package(GTest CONFIG REQUIRED)

include(GoogleTest)

# gtest_discover_tests 默认只给 5 秒探测超时。探测阶段只是跑一次
# `--gtest_list_tests` 列出用例名，不是正确性门禁；但它要装载 DuckDB/Qt 的
# DLL 并做静态初始化，机器负载高时（本机并行两条全量构建、CI 共享 runner、
# 刚写完的 DLL 正被杀毒软件扫描）5 秒会被打爆，表现为"链接成功但 build 失败"。
# 放宽到 60s：真挂死的 exe 仍然会失败，只是不会因瞬时争抢误报。
set(QFT_GTEST_DISCOVERY_TIMEOUT 60 CACHE STRING "gtest 探测超时（秒）")

function(qft_gtest_discover target)
  gtest_discover_tests(${target} DISCOVERY_TIMEOUT ${QFT_GTEST_DISCOVERY_TIMEOUT})
endfunction()

add_executable(qft_smoke_tests smoke_test.cpp)
target_link_libraries(qft_smoke_tests PRIVATE qft_core GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_smoke_tests)

add_executable(qft_core_tests
    test_result.cpp
    test_decimal.cpp
    test_money.cpp
    test_time.cpp
    test_config.cpp
    test_log.cpp
    test_guard.cpp
)
target_link_libraries(qft_core_tests PRIVATE qft_core GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_core_tests)

add_executable(qft_chart_math_tests test_chart_math.cpp)
target_include_directories(qft_chart_math_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/desktop")
target_link_libraries(qft_chart_math_tests PRIVATE GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_chart_math_tests)

add_executable(qft_indicators_tests test_indicators.cpp)
target_link_libraries(qft_indicators_tests PRIVATE qft_indicators GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_indicators_tests)

add_executable(qft_engine_tests test_engine.cpp)
target_link_libraries(qft_engine_tests PRIVATE qft_engine GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_engine_tests)

add_executable(qft_optimize_tests test_optimize.cpp)
target_include_directories(qft_optimize_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/cli")
target_link_libraries(qft_optimize_tests PRIVATE qft_engine GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_optimize_tests)

add_executable(qft_market_tests test_market.cpp)
target_link_libraries(qft_market_tests PRIVATE qft_market GTest::gtest GTest::gtest_main)
if(TARGET duckdb)
    target_link_libraries(qft_market_tests PRIVATE duckdb)
elseif(TARGET duckdb::duckdb)
    target_link_libraries(qft_market_tests PRIVATE duckdb::duckdb)
endif()
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_test_market_duckdb_type duckdb TYPE)
    if(NOT _qft_test_market_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_market_tests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_market_tests>")
    endif()
endif()
qft_gtest_discover(qft_market_tests)

# kline 字段映射往返测试：设置 QFT_KLINE_RECONCILE_ROOT 后用官方 1m 做 3 日往返，
# 未设置则跳过。它只验证 JSON→KlineRow 映射，不是实时数据的对账。
add_executable(qft_kline_parse_tests test_kline_parse.cpp)
target_link_libraries(qft_kline_parse_tests PRIVATE qft_market qft_storage GTest::gtest GTest::gtest_main)
if(TARGET duckdb)
    target_link_libraries(qft_kline_parse_tests PRIVATE duckdb)
elseif(TARGET duckdb::duckdb)
    target_link_libraries(qft_kline_parse_tests PRIVATE duckdb::duckdb)
endif()
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_test_reconcile_duckdb_type duckdb TYPE)
    if(NOT _qft_test_reconcile_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_kline_parse_tests POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_kline_parse_tests>")
    endif()
endif()
qft_gtest_discover(qft_kline_parse_tests)

# aggTrade ↔ kline 交叉流对拍（离线 fixture，不依赖外网）。
add_executable(qft_kline_crossflow_tests test_kline_crossflow.cpp)
target_link_libraries(qft_kline_crossflow_tests PRIVATE qft_market GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_kline_crossflow_tests)

# CTP 行情采集层离线测试：假适配器驱动回调，不需要厂商 SDK。
if(TARGET qft_market_ctp)
    add_executable(qft_market_ctp_tests test_market_ctp.cpp)
    target_link_libraries(qft_market_ctp_tests PRIVATE qft_market_ctp GTest::gtest
                          GTest::gtest_main)
    gtest_discover_tests(qft_market_ctp_tests)
endif()

# 需要 Qt 的重连测试单独成目标；core-only 预设不会构建它。
if(TARGET qft_market_ws)
    add_executable(qft_market_reconnect_tests test_market_reconnect.cpp)
    # 假 WS 服务直接用 Qt 类型，必须显式拿 Qt 头文件路径（qft_market_ws 刻意不传播）。
    target_link_libraries(qft_market_reconnect_tests PRIVATE qft_market_ws qft_market Qt6::Core
                          Qt6::Network GTest::gtest)
    include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
    qft_deploy_qt_runtime(qft_market_reconnect_tests Core Network)
    qft_gtest_discover(qft_market_reconnect_tests)
endif()

# 桌面桥接层的离线测试：假端口驱动 tick/状态切换，不连真 WS。
# 桥实现放在 apps/desktop，直接编进测试目标；Q_OBJECT 需要 AUTOMOC。
if(TARGET qft_market_ws)
    add_executable(qft_live_bridge_tests
        test_live_bridge.cpp
        "${CMAKE_SOURCE_DIR}/apps/desktop/live_feed_bridge.cpp"
    )
    set_target_properties(qft_live_bridge_tests PROPERTIES AUTOMOC ON)
    target_include_directories(qft_live_bridge_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/desktop")
    target_link_libraries(qft_live_bridge_tests PRIVATE qft_market Qt6::Core GTest::gtest
                          GTest::gtest_main)
    include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
    qft_deploy_qt_runtime(qft_live_bridge_tests Core)
    qft_gtest_discover(qft_live_bridge_tests)
endif()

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
qft_gtest_discover(qft_storage_tests)

# ADR-039：Python 离线研究层与 C++ 回测的逐字段黄金对拍。
# 只需 Python 解释器 + qft-cli，黄金链路不依赖第三方 Python 包。
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND TARGET qft_cli)
    add_test(NAME Research.GoldenMatchesCppBacktest
        COMMAND "${CMAKE_COMMAND}"
            "-DPYTHON_EXE=${Python3_EXECUTABLE}"
            "-DCLI_EXE=$<TARGET_FILE:qft_cli>"
            "-DRESEARCH_DIR=${CMAKE_SOURCE_DIR}/research"
            "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/research-golden"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_research_golden.cmake"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()
