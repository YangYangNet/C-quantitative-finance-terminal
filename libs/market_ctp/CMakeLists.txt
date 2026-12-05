add_library(qft_market_ctp STATIC
    src/ctp_feed.cpp
    src/ctp_md_api.cpp
    src/ctp_session_calendar.cpp
    src/ctp_types.cpp
)

target_include_directories(qft_market_ctp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# 只复用 market 的端口契约/有界队列/节流器；不修改也不链接 market_ws。
target_link_libraries(qft_market_ctp PUBLIC qft_core qft_market)
