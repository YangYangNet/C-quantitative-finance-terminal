add_library(qft_domain STATIC
    src/order.cpp
    src/risk_gate.cpp
)

target_include_directories(qft_domain PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 领域层只允许依赖 core：Qt / duckdb / CTP / storage 都不得进入链接面。
# 这条约束由 tests/check_domain_deps.cmake 在 CI 里静态守卫。
target_link_libraries(qft_domain PUBLIC qft_core)
