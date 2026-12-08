# 可选目标：CTP 交易 SDK 不在 vcpkg 里，也不入库；缺 SDK 时核心翻译层照常构建。
# QFT_CTP_SDK_STUB=ON 时用仓库内的测试桩头/桩库，专供 CI 编译会话层与 --feed ctp。
if(QFT_CTP_SDK_STUB)
    if(NOT QFT_BUILD_TRADE_CTP_SDK)
        message(FATAL_ERROR "QFT_CTP_SDK_STUB=ON 需要同时打开 QFT_BUILD_TRADE_CTP_SDK")
    endif()
    add_library(ctp_td_api_stub STATIC stub/src/ctp_trader_api_stub.cpp)
    target_include_directories(ctp_td_api_stub PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/stub/include")
    set(CTP_TD_API_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/stub/include")
    set(CTP_TD_API_LIBRARY ctp_td_api_stub)
else()
    find_path(CTP_TD_API_INCLUDE_DIR
        NAMES ThostFtdcTraderApi.h
        HINTS ${QFT_CTP_SDK_ROOT} $ENV{QFT_CTP_SDK_ROOT}
        PATH_SUFFIXES include Include
    )
    find_library(CTP_TD_API_LIBRARY
        NAMES thosttraderapi_se thosttraderapi
        HINTS ${QFT_CTP_SDK_ROOT} $ENV{QFT_CTP_SDK_ROOT}
        PATH_SUFFIXES lib libs bin
    )
endif()

if(QFT_BUILD_TRADE_CTP_SDK AND (NOT CTP_TD_API_INCLUDE_DIR OR NOT CTP_TD_API_LIBRARY))
    message(FATAL_ERROR
        "QFT_BUILD_TRADE_CTP_SDK=ON 但找不到 CTP 交易 API：请设置 "
        "-DQFT_CTP_SDK_ROOT=<包含 ThostFtdcTraderApi.h 与 thosttraderapi_se.lib 的目录>，"
        "或打开 -DQFT_CTP_SDK_STUB=ON 使用测试桩")
endif()

if(QFT_BUILD_TRADE_CTP_SDK AND CTP_TD_API_INCLUDE_DIR AND CTP_TD_API_LIBRARY)
    add_library(qft_trade_ctp_sdk STATIC src/trader_sdk_adapter.cpp)
    target_include_directories(qft_trade_ctp_sdk
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
        PRIVATE ${CTP_TD_API_INCLUDE_DIR}
    )
    target_link_libraries(qft_trade_ctp_sdk PUBLIC qft_trade_ctp PRIVATE ${CTP_TD_API_LIBRARY})
    target_compile_definitions(qft_trade_ctp_sdk PUBLIC QFT_HAS_TRADE_CTP_SDK=1)
endif()
