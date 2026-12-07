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

add_executable(qft_domain_tests
    test_domain_order.cpp
    test_risk_gate.cpp
)
target_link_libraries(qft_domain_tests PRIVATE qft_domain GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_domain_tests)

# M5 验收 A/B/C + B'：400 笔固定种子剧本 + SQLite 审计恢复。
# simtrade 本身仍不依赖 SQLite；这里是测试作为存储层的消费者。
add_executable(qft_simtrade_tests test_simtrade.cpp)
target_link_libraries(qft_simtrade_tests PRIVATE qft_simtrade qft_domain qft_storage
                      GTest::gtest GTest::gtest_main)
include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_linked_runtime(qft_simtrade_tests unofficial::sqlite3::sqlite3 duckdb)
gtest_discover_tests(qft_simtrade_tests)

# 交易 CTP 适配器核心：纯翻译/重绑定/去重，不链接厂商 SDK。
add_executable(qft_trade_ctp_tests test_trade_ctp.cpp)
target_link_libraries(qft_trade_ctp_tests PRIVATE qft_trade_ctp GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_trade_ctp_tests)

# CI 守卫：领域层只依赖 core，禁止 Qt / duckdb / CTP / storage 渗入。
add_test(NAME Domain.DependencyBoundary
         COMMAND "${CMAKE_COMMAND}"
                 -DQFT_SOURCE_DIR=${CMAKE_SOURCE_DIR}
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/check_domain_deps.cmake")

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

add_executable(qft_optimize_tests test_optimize.cpp)
target_include_directories(qft_optimize_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/cli")
target_link_libraries(qft_optimize_tests PRIVATE qft_engine GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_optimize_tests)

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
gtest_discover_tests(qft_market_tests)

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
gtest_discover_tests(qft_kline_parse_tests)

# aggTrade ↔ kline 交叉流对拍（离线 fixture，不依赖外网）。
add_executable(qft_kline_crossflow_tests test_kline_crossflow.cpp)
target_link_libraries(qft_kline_crossflow_tests PRIVATE qft_market GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_kline_crossflow_tests)

# 需要 Qt 的重连测试单独成目标；core-only 预设不会构建它。
if(TARGET qft_market_ws)
    add_executable(qft_market_reconnect_tests test_market_reconnect.cpp)
    # 假 WS 服务直接用 Qt 类型，必须显式拿 Qt 头文件路径（qft_market_ws 刻意不传播）。
    target_link_libraries(qft_market_reconnect_tests PRIVATE qft_market_ws qft_market Qt6::Core
                          Qt6::Network GTest::gtest)
    include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
    qft_deploy_qt_runtime(qft_market_reconnect_tests Core Network)
    gtest_discover_tests(qft_market_reconnect_tests)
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
    gtest_discover_tests(qft_live_bridge_tests)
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
gtest_discover_tests(qft_storage_tests)
