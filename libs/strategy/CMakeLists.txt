add_library(qft_strategy STATIC src/params.cpp src/ma_cross.cpp src/registry.cpp src/sandbox.cpp)

# 模型版本带代码哈希：ma_cross.cpp 内容变化时版本号自动变化，历史决策可溯源到具体代码。
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/src/ma_cross.cpp" QFT_MA_CROSS_SHA256)
string(SUBSTRING "${QFT_MA_CROSS_SHA256}" 0 8 QFT_MA_CROSS_HASH)
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/include/qft/strategy/version_generated.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/qft/strategy/version_generated.hpp")

target_include_directories(qft_strategy PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(qft_strategy PUBLIC qft_core qft_engine qft_market)
