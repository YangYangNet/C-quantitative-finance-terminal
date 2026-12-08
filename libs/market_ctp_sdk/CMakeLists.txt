# 可选目标：本机没有 CTP 厂商 SDK 时完全不参与构建（默认 OFF）。
find_path(CTP_MD_API_INCLUDE_DIR
    NAMES ThostFtdcMdApi.h
    HINTS ${QFT_CTP_SDK_ROOT} $ENV{QFT_CTP_SDK_ROOT}
    PATH_SUFFIXES include Include
)
find_library(CTP_MD_API_LIBRARY
    NAMES thostmduserapi_se thostmduserapi
    HINTS ${QFT_CTP_SDK_ROOT} $ENV{QFT_CTP_SDK_ROOT}
    PATH_SUFFIXES lib libs bin
)
if(NOT CTP_MD_API_INCLUDE_DIR OR NOT CTP_MD_API_LIBRARY)
    message(FATAL_ERROR
        "QFT_BUILD_CTP_SDK=ON 但找不到 CTP 行情 API：请设置 "
        "-DQFT_CTP_SDK_ROOT=<包含 ThostFtdcMdApi.h 与 thostmduserapi_se.lib 的目录>")
endif()

add_library(qft_market_ctp_sdk STATIC src/ctp_sdk_adapter.cpp)
target_include_directories(qft_market_ctp_sdk
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CTP_MD_API_INCLUDE_DIR}
)
target_link_libraries(qft_market_ctp_sdk PUBLIC qft_market_ctp PRIVATE ${CTP_MD_API_LIBRARY})
target_compile_definitions(qft_market_ctp_sdk PUBLIC QFT_HAS_CTP_SDK=1)
