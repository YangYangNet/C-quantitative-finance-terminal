add_library(qft_trade_ctp STATIC
    src/ctp_fields.cpp
    src/daily_report.cpp
    src/order_binding.cpp
    src/reconciliation.cpp
    src/report_translator.cpp
)

target_include_directories(qft_trade_ctp PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 核心翻译层只依赖 domain + core，不 include 厂商头（ADR-026/ADR-030）。
# 真实 SDK 绑定是可选目标 qft_trade_ctp_sdk，另见其 CMakeLists。
target_link_libraries(qft_trade_ctp PUBLIC qft_domain qft_core)
