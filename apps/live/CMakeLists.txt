set(CMAKE_AUTOMOC ON)

add_executable(qft_live main.cpp ctp_main.cpp)
set_target_properties(qft_live PROPERTIES OUTPUT_NAME qft-live)
# CLI 自己用 QCoreApplication/QTimer，Qt 头文件路径要显式声明。
target_link_libraries(qft_live PRIVATE qft_market_ws qft_market qft_market_ctp qft_core
                      qft_storage Qt6::Core Qt6::Network)
if(TARGET qft_market_ctp_sdk)
    target_link_libraries(qft_live PRIVATE qft_market_ctp_sdk)
endif()

# DLL 放到 exe 旁边，避免启动时找不到 DuckDB / Qt Network。
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_live_duckdb_type duckdb TYPE)
    if(NOT _qft_live_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_live POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_live>")
    endif()
endif()

# qft-live 是直接给用户的命令行程序：不能要求用户先设 QT_ROOT/PATH。
include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_qt_runtime(qft_live Core Network)

# 交易侧离线入口：不依赖 Qt，--feed sim 可独立跑通审计落库与重启恢复。
add_executable(qft_trade trade_main.cpp)
set_target_properties(qft_trade PROPERTIES OUTPUT_NAME qft-trade)
target_link_libraries(qft_trade PRIVATE qft_simtrade qft_storage qft_trade_ctp qft_domain qft_core)
if(TARGET qft_trade_ctp_sdk)
    target_link_libraries(qft_trade PRIVATE qft_trade_ctp_sdk)
    # 真实厂商 SDK 的导入库只带链接期符号，运行时 DLL 必须放在 exe 旁边；
    # 桩构建没有这份 DLL，跳过。
    if(WIN32 AND NOT QFT_CTP_SDK_STUB AND QFT_CTP_SDK_ROOT)
        add_custom_command(TARGET qft_trade POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QFT_CTP_SDK_ROOT}/bin/thosttraderapi_se.dll"
                "$<TARGET_FILE_DIR:qft_trade>")
    endif()
endif()
qft_deploy_linked_runtime(qft_trade sqlite3 duckdb)
