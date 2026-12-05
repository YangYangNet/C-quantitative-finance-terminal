# Qt 依赖单独成库：core-only 预设仍然能在没有 Qt 的环境下构建 CLI/测试。
set(CMAKE_AUTOMOC ON)

add_library(qft_market_ws STATIC src/binance_feed.cpp)
target_include_directories(qft_market_ws PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# 公共头用 PIMPL 藏掉 Qt，Qt 只作为链接依赖传播给可执行目标。
target_link_libraries(qft_market_ws PUBLIC qft_market PRIVATE Qt6::Core Qt6::Network)
