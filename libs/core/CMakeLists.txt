add_library(qft_core STATIC
    src/decimal.cpp
    src/money.cpp
    src/time.cpp
    src/log.cpp
    src/config.cpp
    src/guard.cpp
)

# 生成的 version.hpp 与手写头文件同一 include 根。
target_include_directories(qft_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/generated>
    $<INSTALL_INTERFACE:include>
)

# 第三方依赖不向上传播：公共头文件只暴露标准库类型与 QFT 自己的类型。
target_link_libraries(qft_core PRIVATE
    fmt::fmt
    spdlog::spdlog
    tomlplusplus::tomlplusplus
)
