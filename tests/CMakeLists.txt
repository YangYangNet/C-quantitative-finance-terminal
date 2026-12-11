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

add_executable(qft_domain_tests
    test_domain_order.cpp
    test_domain_order_matrix.cpp
    test_risk_gate.cpp
)
target_link_libraries(qft_domain_tests PRIVATE qft_domain GTest::gtest GTest::gtest_main)
qft_gtest_discover(qft_domain_tests)

# M5 验收 A/B/C + B'：400 笔固定种子剧本 + SQLite 审计恢复。
# simtrade 本身仍不依赖 SQLite；这里是测试作为存储层的消费者。
add_executable(qft_simtrade_tests test_simtrade.cpp)
target_link_libraries(qft_simtrade_tests PRIVATE qft_simtrade qft_domain qft_storage
                      GTest::gtest GTest::gtest_main)
include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_linked_runtime(qft_simtrade_tests unofficial::sqlite3::sqlite3 duckdb)
qft_gtest_discover(qft_simtrade_tests)

# 交易 CTP 适配器核心：纯翻译/重绑定/去重，不链接厂商 SDK。
add_executable(qft_trade_ctp_tests test_trade_ctp.cpp)
target_link_libraries(qft_trade_ctp_tests PRIVATE qft_trade_ctp GTest::gtest GTest::gtest_main)

# 可选交叉校验：给出官方 6.7.11 头文件目录时，golden 单测直接对照 #define。
# 不提供时只跑仓库内的逐条 golden（仍然会校验 ActionFlag/SubmitStatus 全表）。
set(QFT_CTP_HEADER_DIR "$ENV{QFT_CTP_HEADER_DIR}" CACHE PATH
    "官方 CTP 6.7.11 include 目录，用于协议常量交叉校验（也可设同名环境变量）")
set(_ctp_header "${QFT_CTP_HEADER_DIR}/ThostFtdcUserApiDataType.h")
if(QFT_CTP_HEADER_DIR AND EXISTS "${_ctp_header}")
  set(_ctp_golden_macros
      THOST_FTDC_D_Buy THOST_FTDC_D_Sell
      THOST_FTDC_OF_Open THOST_FTDC_OF_Close THOST_FTDC_OF_ForceClose
      THOST_FTDC_OF_CloseToday THOST_FTDC_OF_CloseYesterday
      THOST_FTDC_OPT_AnyPrice THOST_FTDC_OPT_LimitPrice THOST_FTDC_OPT_BestPrice
      THOST_FTDC_OPT_LastPrice THOST_FTDC_OPT_LastPricePlusOneTicks
      THOST_FTDC_OPT_LastPricePlusTwoTicks THOST_FTDC_OPT_LastPricePlusThreeTicks
      THOST_FTDC_OPT_AskPrice1 THOST_FTDC_OPT_AskPrice1PlusOneTicks
      THOST_FTDC_OPT_AskPrice1PlusTwoTicks THOST_FTDC_OPT_AskPrice1PlusThreeTicks
      THOST_FTDC_OPT_BidPrice1 THOST_FTDC_OPT_BidPrice1PlusOneTicks
      THOST_FTDC_OPT_BidPrice1PlusTwoTicks THOST_FTDC_OPT_BidPrice1PlusThreeTicks
      THOST_FTDC_OPT_FiveLevelPrice
      THOST_FTDC_TC_IOC THOST_FTDC_TC_GFS THOST_FTDC_TC_GFD
      THOST_FTDC_TC_GTD THOST_FTDC_TC_GTC THOST_FTDC_TC_GFA
      THOST_FTDC_VC_AV THOST_FTDC_VC_MV THOST_FTDC_VC_CV
      THOST_FTDC_CC_Immediately THOST_FTDC_CC_Touch THOST_FTDC_CC_TouchProfit
      THOST_FTDC_CC_ParkedOrder THOST_FTDC_CC_LastPriceGreaterThanStopPrice
      THOST_FTDC_CC_LastPriceGreaterEqualStopPrice
      THOST_FTDC_CC_LastPriceLesserThanStopPrice
      THOST_FTDC_CC_LastPriceLesserEqualStopPrice
      THOST_FTDC_CC_AskPriceGreaterThanStopPrice
      THOST_FTDC_CC_AskPriceGreaterEqualStopPrice
      THOST_FTDC_CC_AskPriceLesserThanStopPrice
      THOST_FTDC_CC_AskPriceLesserEqualStopPrice
      THOST_FTDC_CC_BidPriceGreaterThanStopPrice
      THOST_FTDC_CC_BidPriceGreaterEqualStopPrice
      THOST_FTDC_CC_BidPriceLesserThanStopPrice
      THOST_FTDC_CC_BidPriceLesserEqualStopPrice
      THOST_FTDC_HF_Speculation THOST_FTDC_HF_Arbitrage THOST_FTDC_HF_Hedge
      THOST_FTDC_HF_MarketMaker THOST_FTDC_HF_SpecHedge THOST_FTDC_HF_HedgeSpec
      THOST_FTDC_FCC_NotForceClose THOST_FTDC_FCC_LackDeposit
      THOST_FTDC_FCC_ClientOverPositionLimit THOST_FTDC_FCC_MemberOverPositionLimit
      THOST_FTDC_FCC_NotMultiple THOST_FTDC_FCC_Violation THOST_FTDC_FCC_Other
      THOST_FTDC_FCC_PersonDeliv THOST_FTDC_FCC_Notverifycapital
      THOST_FTDC_FCC_LocalLackDeposit THOST_FTDC_FCC_LocalViolationNocheck
      THOST_FTDC_FCC_LocalViolation
      THOST_FTDC_AF_Delete THOST_FTDC_AF_Modify
      THOST_FTDC_OSS_InsertSubmitted THOST_FTDC_OSS_CancelSubmitted
      THOST_FTDC_OSS_ModifySubmitted THOST_FTDC_OSS_Accepted
      THOST_FTDC_OSS_InsertRejected THOST_FTDC_OSS_CancelRejected
      THOST_FTDC_OSS_ModifyRejected
      THOST_FTDC_OST_AllTraded THOST_FTDC_OST_PartTradedQueueing
      THOST_FTDC_OST_PartTradedNotQueueing THOST_FTDC_OST_NoTradeQueueing
      THOST_FTDC_OST_NoTradeNotQueueing THOST_FTDC_OST_Canceled
      THOST_FTDC_OST_Unknown THOST_FTDC_OST_NotTouched THOST_FTDC_OST_Touched)
  set(_ctp_golden_header "${CMAKE_CURRENT_BINARY_DIR}/ctp_official_golden.hpp")
  add_custom_command(
    OUTPUT "${_ctp_golden_header}"
    COMMAND "${CMAKE_COMMAND}"
      "-DQFT_CTP_HEADER=${_ctp_header}"
      "-DOUTPUT=${_ctp_golden_header}"
      "-DMACROS=${_ctp_golden_macros}"
      -P "${CMAKE_SOURCE_DIR}/cmake/ctp_header_golden.cmake"
    DEPENDS "${_ctp_header}" "${CMAKE_SOURCE_DIR}/cmake/ctp_header_golden.cmake"
    VERBATIM)
  add_custom_target(qft_ctp_header_golden DEPENDS "${_ctp_golden_header}")
  add_dependencies(qft_trade_ctp_tests qft_ctp_header_golden)
  target_include_directories(qft_trade_ctp_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_compile_definitions(qft_trade_ctp_tests PRIVATE QFT_CTP_HAS_OFFICIAL_HEADER=1)
else()
  message(STATUS "未提供 QFT_CTP_HEADER_DIR：仅使用仓库内逐条 golden，不做厂商头交叉校验")
endif()
qft_gtest_discover(qft_trade_ctp_tests)

# 会话层测试直接操作 qft::ctp_stub 的行为开关，只在桩构建里有意义；
# 真实 SDK 构建只产出 qft-trade，联调走 SimNow 四步，不在这里跑桩断言。
if(TARGET qft_trade_ctp_sdk AND QFT_CTP_SDK_STUB)
    add_executable(qft_trade_ctp_sdk_tests test_trade_ctp_sdk.cpp)
    if(QFT_CTP_SDK_STUB)
        target_include_directories(qft_trade_ctp_sdk_tests PRIVATE
            "${CMAKE_SOURCE_DIR}/libs/trade_ctp_sdk/stub/include")
    endif()
    target_link_libraries(qft_trade_ctp_sdk_tests PRIVATE qft_trade_ctp_sdk GTest::gtest
                          GTest::gtest_main)
    qft_gtest_discover(qft_trade_ctp_sdk_tests)

    # 端到端：桩柜台自动成交 → 回报落 SQLite → 重启查单对账。
    if(TARGET qft_trade)
        set(_ctp_cli_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_cli_orders.db")
        add_test(NAME TradeCtp.CliStubDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_cli_db}")
        set_tests_properties(TradeCtp.CliStubDbClean PROPERTIES FIXTURES_SETUP ctp_cli_db)
        add_test(NAME TradeCtp.CliStubClosedLoop
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_cli_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 5000)
        set_tests_properties(TradeCtp.CliStubClosedLoop PROPERTIES
            FIXTURES_REQUIRED ctp_cli_db
            ENVIRONMENT "QFT_CTP_STUB_FILL=1")

        # 第二条端到端路径：在途撤单 → Canceled 落库 → 重启查单对账。
        set(_ctp_cancel_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_cancel_orders.db")
        add_test(NAME TradeCtp.CliStubCancelDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_cancel_db}")
        set_tests_properties(TradeCtp.CliStubCancelDbClean PROPERTIES
            FIXTURES_SETUP ctp_cancel_db)
        add_test(NAME TradeCtp.CliStubCancel
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_cancel_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 5000
                --cancel-after-ms 200)
        set_tests_properties(TradeCtp.CliStubCancel PROPERTIES FIXTURES_REQUIRED ctp_cancel_db)
        add_test(NAME TradeCtp.CliStubCancelRestart
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_cancel_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 5000)
        set_tests_properties(TradeCtp.CliStubCancelRestart PROPERTIES
            FIXTURES_REQUIRED ctp_cancel_db
            DEPENDS TradeCtp.CliStubCancel)

        # 风控回归：手填权益/可用资金不得进入 ctp 模式，必须 nonzero 退出。
        add_test(NAME TradeCtp.CliRejectsHandInputAccount
            COMMAND "${CMAKE_COMMAND}" -E env
                "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_cli_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 100
                --equity 999999999 --available 999999999)
        set_tests_properties(TradeCtp.CliRejectsHandInputAccount PROPERTIES
            WILL_FAIL TRUE)

        # --price 必须走定点解析：旧 stoll("3100.5") 会在尾随字符处失败。
        set(_ctp_decimal_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_decimal_orders.db")
        add_test(NAME TradeCtp.CliFractionalPriceDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_decimal_db}")
        set_tests_properties(TradeCtp.CliFractionalPriceDbClean PROPERTIES
            FIXTURES_SETUP ctp_decimal_db)
        add_test(NAME TradeCtp.CliFractionalPrice
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_decimal_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3100.5 --qty 1 --multiplier 10 --last-price 3100.5 --wait-ms 5000)
        set_tests_properties(TradeCtp.CliFractionalPrice PROPERTIES
            FIXTURES_REQUIRED ctp_decimal_db
            ENVIRONMENT "QFT_CTP_STUB_FILL=1")

        add_test(NAME TradeCtp.CliRequiresExchange
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_decimal_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 100)
        set_tests_properties(TradeCtp.CliRequiresExchange PROPERTIES WILL_FAIL TRUE)

        # 单次登录探测：到 Ready 就退出，不需要交易参数，输出必须带 trading_day。
        # 探测是 16:00 验证新密码的唯一入口，不能只靠手工跑一遍就算数。
        set(_ctp_probe_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_probe_orders.db")
        add_test(NAME TradeCtp.CliProbeDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_probe_db}")
        set_tests_properties(TradeCtp.CliProbeDbClean PROPERTIES FIXTURES_SETUP ctp_probe_db)
        add_test(NAME TradeCtp.CliProbe
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_probe_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --probe)
        set_tests_properties(TradeCtp.CliProbe PROPERTIES
            FIXTURES_REQUIRED ctp_probe_db
            PASS_REGULAR_EXPRESSION "登录探测通过 trading_day="
            # 反向断言：早退块若被挪到下单之后，正向输出仍会出现，但审计落库也会发生。
            FAIL_REGULAR_EXPRESSION "审计落库")

        # --probe 只能用于 ctp：sim 没有 CTP 会话，静默忽略会让人误以为密码验过了。
        # 用 check_exit_code 同时锁 exit=2 与拒绝提示：CTest 的 WILL_FAIL 组合
        # 在 exit 非 0 时提示文本不匹配也会 PASS，挡不住"提示删了照样绿"。
        add_test(NAME TradeCtp.CliProbeRejectsSim
            COMMAND "${CMAKE_COMMAND}"
                "-DEXE=$<TARGET_FILE:qft_trade>"
                "-DARGS=--feed;sim;--probe;--db;${CMAKE_CURRENT_BINARY_DIR}/ctp_probe_reject_sim.db"
                "-DEXPECT=2"
                # 正则只用 ASCII：exe 写 GBK、CMake 脚本按 UTF-8 传参，中文逐字节对不上。
                "-DREGEX=--probe.*--feed ctp"
                -P "${CMAKE_SOURCE_DIR}/tests/check_exit_code.cmake")

        # sim-only 参数必须在探测早退之前被拒绝：否则 --probe --equity 会 exit 0，
        # 让人误以为探测走过了完整校验。
        add_test(NAME TradeCtp.CliProbeRejectsEquity
            COMMAND "${CMAKE_COMMAND}"
                "-DEXE=$<TARGET_FILE:qft_trade>"
                "-DARGS=--feed;ctp;--probe;--equity;100;--db;${CMAKE_CURRENT_BINARY_DIR}/ctp_probe_reject_equity.db;--front;tcp://stub:1;--broker;9999;--investor;stub-user;--app-id;stub_app;--auth-code;stub_code;--instrument;rb2610;--exchange;SHFE"
                "-DEXPECT=2"
                # 同上：只有 ASCII 片段在 GBK→UTF-8 混编下仍然逐字节稳定。
                "-DREGEX=ctp.*--equity/--available"
                -P "${CMAKE_SOURCE_DIR}/tests/check_exit_code.cmake")

        # 探测必须先于账本打开：用 sim 写入一张 ctp 入口不认识的种子单，再拿同一个库
        # 跑 --probe。若早退被挪到 recover_orders 之后，会因"不认识的订单"return 2。
        set(_ctp_probe_reuse_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_probe_reuse_orders.db")
        add_test(NAME TradeCtp.CliProbeReuseDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_probe_reuse_db}")
        set_tests_properties(TradeCtp.CliProbeReuseDbClean PROPERTIES FIXTURES_SETUP ctp_probe_reuse_db)
        add_test(NAME TradeCtp.CliProbeReuseDbSeed
            COMMAND "$<TARGET_FILE:qft_trade>" --feed sim --db "${_ctp_probe_reuse_db}")
        set_tests_properties(TradeCtp.CliProbeReuseDbSeed PROPERTIES
            FIXTURES_REQUIRED ctp_probe_reuse_db
            FIXTURES_SETUP ctp_probe_seeded
            # 正向断言：sim 若不再写种子单，这条会退化成"空库探测"而静默通过。
            PASS_REGULAR_EXPRESSION "写入 [0-9]+ 条事件")
        add_test(NAME TradeCtp.CliProbeReuseDb
            COMMAND "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_probe_reuse_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --probe)
        set_tests_properties(TradeCtp.CliProbeReuseDb PROPERTIES
            FIXTURES_REQUIRED ctp_probe_seeded
            PASS_REGULAR_EXPRESSION "登录探测通过 trading_day="
            FAIL_REGULAR_EXPRESSION "审计库含本入口不认识的订单|审计落库")

        # 撤单三次都失败：非零退出，摘要里 cancel_unconfirmed 必须为 1。
        set(_ctp_cancel_fail_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_cancel_fail_orders.db")
        add_test(NAME TradeCtp.CliCancelRetriesExhaustedDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_cancel_fail_db}")
        set_tests_properties(TradeCtp.CliCancelRetriesExhaustedDbClean PROPERTIES
            FIXTURES_SETUP ctp_cancel_fail_db)
        add_test(NAME TradeCtp.CliCancelRetriesExhausted
            COMMAND "${CMAKE_COMMAND}" -E env "QFT_CTP_STUB_CANCEL_REJECT=1505"
                "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_cancel_fail_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 300
                --cancel-after-ms 20 --cancel-timeout-ms 20)
        set_tests_properties(TradeCtp.CliCancelRetriesExhausted PROPERTIES
            FIXTURES_REQUIRED ctp_cancel_fail_db
            WILL_FAIL TRUE)

        # --strict：撤单未确认必须让进程以非零退出（退出码 3），不能只打一行日志。
        # 场景：成交延迟 1200ms，撤单在 200ms 发出且被拒 → 撤单未确认；随后单成交
        # 到终态，流程正常走完，最后由 --strict 判定失败。
        set(_ctp_strict_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_strict_orders.db")
        add_test(NAME TradeCtp.CliStrictCancelUnconfirmedDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_strict_db}")
        set_tests_properties(TradeCtp.CliStrictCancelUnconfirmedDbClean PROPERTIES
            FIXTURES_SETUP ctp_strict_db)
        add_test(NAME TradeCtp.CliStrictCancelUnconfirmed
            COMMAND "${CMAKE_COMMAND}"
                "-DEXE=$<TARGET_FILE:qft_trade>"
                "-DARGS=--feed;ctp;--db;${_ctp_strict_db};--front;tcp://stub:1;--broker;9999;--investor;stub-user;--app-id;stub_app;--auth-code;stub_code;--instrument;rb2610;--exchange;SHFE;--price;3490;--qty;1;--multiplier;10;--last-price;3490;--wait-ms;5000;--cancel-after-ms;200;--cancel-timeout-ms;50;--strict"
                "-DEXPECT=3"
                -P "${CMAKE_SOURCE_DIR}/tests/check_exit_code.cmake")
        set_tests_properties(TradeCtp.CliStrictCancelUnconfirmed PROPERTIES
            FIXTURES_REQUIRED ctp_strict_db
            ENVIRONMENT "QFT_CTP_STUB_FILL=1;QFT_CTP_STUB_CANCEL_REJECT=1505;QFT_CTP_STUB_FILL_DELAY_MS=1200")

        # 资金查询失败：事件刷新后快照无效，风控必须拒单而不是用旧值下单。
        set(_ctp_acct_fail_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_acct_fail_orders.db")
        add_test(NAME TradeCtp.CliAccountRefreshFailureDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_acct_fail_db}")
        set_tests_properties(TradeCtp.CliAccountRefreshFailureDbClean PROPERTIES
            FIXTURES_SETUP ctp_acct_fail_db)
        add_test(NAME TradeCtp.CliAccountRefreshFailure
            COMMAND "${CMAKE_COMMAND}" -E env
                "QFT_CTP_STUB_FILL=1" "QFT_CTP_STUB_ACCOUNT_FAIL=1"
                "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_acct_fail_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 500)
        set_tests_properties(TradeCtp.CliAccountRefreshFailure PROPERTIES
            FIXTURES_REQUIRED ctp_acct_fail_db
            WILL_FAIL TRUE)

        # 结算对账：先跑一笔成交生成本地账本，再让桩注入三类柜台差异，
        # 每类都必须产出对应的差异记录并让进程以非零退出（拒单停摆）。
        set(_ctp_recon_db "${CMAKE_CURRENT_BINARY_DIR}/ctp_recon_orders.db")
        add_test(NAME TradeCtp.CliReconcileSeedDbClean
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${_ctp_recon_db}")
        set_tests_properties(TradeCtp.CliReconcileSeedDbClean PROPERTIES
            FIXTURES_SETUP ctp_recon_db)
        add_test(NAME TradeCtp.CliReconcileSeed
            COMMAND "${CMAKE_COMMAND}" -E env "QFT_CTP_STUB_FILL=1"
                "$<TARGET_FILE:qft_trade>" --feed ctp --db "${_ctp_recon_db}"
                --front tcp://stub:1 --broker 9999 --investor stub-user
                --app-id stub_app --auth-code stub_code --instrument rb2610 --exchange SHFE
                --price 3490 --qty 1 --multiplier 10 --last-price 3490 --wait-ms 2000)
        set_tests_properties(TradeCtp.CliReconcileSeed PROPERTIES
            FIXTURES_SETUP ctp_recon_db)
        set(_ctp_recon_args --feed;ctp;--reconcile;--db;${_ctp_recon_db};--front;tcp://stub:1;
            --broker;9999;--investor;stub-user;--app-id;stub_app;--auth-code;stub_code;
            --instrument;rb2610;--exchange;SHFE;--price;3490;--qty;1;--multiplier;10;
            --last-price;3490;--wait-ms;2000;--fee-rate;0.0005)
        # 无差异：柜台与本地一致，退出码 0。
        add_test(NAME TradeCtp.CliReconcileClean
            COMMAND "${CMAKE_COMMAND}"
                "-DEXE=$<TARGET_FILE:qft_trade>"
                "-DARGS=${_ctp_recon_args}"
                "-DEXPECT=0"
                -P "${CMAKE_SOURCE_DIR}/tests/check_exit_code.cmake")
        set_tests_properties(TradeCtp.CliReconcileClean PROPERTIES
            FIXTURES_REQUIRED ctp_recon_db)
        # 三类差异：柜台多一笔 / 少一笔 / 数量不符，都必须非零退出。
        foreach(_case "Warn:extra" "MissingLocal:missing" "QtyMismatch:mismatch")
            string(REPLACE ":" ";" _parts "${_case}")
            list(GET _parts 0 _case_name)
            list(GET _parts 1 _case_env)
            add_test(NAME TradeCtp.CliReconcileDiff${_case_name}
                COMMAND "${CMAKE_COMMAND}"
                    "-DEXE=$<TARGET_FILE:qft_trade>"
                    "-DARGS=${_ctp_recon_args}"
                    "-DEXPECT=4"
                    -P "${CMAKE_SOURCE_DIR}/tests/check_exit_code.cmake")
            set_tests_properties(TradeCtp.CliReconcileDiff${_case_name} PROPERTIES
                FIXTURES_REQUIRED ctp_recon_db
                ENVIRONMENT "QFT_CTP_STUB_RECON_DIFF=${_case_env}")
        endforeach()
    endif()
endif()

# CI 守卫：领域层只依赖 core，禁止 Qt / duckdb / CTP / storage 渗入。
add_test(NAME Domain.DependencyBoundary
         COMMAND "${CMAKE_COMMAND}"
                 -DQFT_SOURCE_DIR=${CMAKE_SOURCE_DIR}
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/check_domain_deps.cmake")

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

# CTP 采集层离线测试：假适配器驱动回调，不需要厂商 SDK 或真实柜台。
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

# 桌面只读投影的纯逻辑判据：中文状态/合约代码/方向色/刷新签名。
if(TARGET qfterm)
    add_executable(qft_audit_models_tests
        test_audit_models.cpp
        "${CMAKE_SOURCE_DIR}/apps/desktop/ui/widgets/audit_models.cpp"
    )
    set_target_properties(qft_audit_models_tests PROPERTIES AUTOMOC ON)
    target_include_directories(qft_audit_models_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps/desktop")
    target_link_libraries(qft_audit_models_tests PRIVATE qft_storage qft_domain Qt6::Widgets
                          GTest::gtest GTest::gtest_main)
    include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
    qft_deploy_qt_runtime(qft_audit_models_tests Widgets Gui Core)
    qft_gtest_discover(qft_audit_models_tests)
endif()

# P1 桌面底表：真写一本 sim 审计库，再让 qfterm 的只读投影读它。
# 只依赖两个 exe 的 CLI，不需要 GUI 交互，release/release-ctp 两条链都能跑。
if(TARGET qfterm AND TARGET qft_trade)
    add_test(NAME DesktopUi.AuditDumpReadsSimLedger
        COMMAND "${CMAKE_COMMAND}"
            "-DTRADE_EXE=$<TARGET_FILE:qft_trade>"
            "-DTERM_EXE=$<TARGET_FILE:qfterm>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_audit_dump.cmake")
endif()
