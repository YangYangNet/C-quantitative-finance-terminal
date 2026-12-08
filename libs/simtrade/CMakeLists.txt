add_library(qft_simtrade STATIC
    src/sim_trader.cpp
    src/matching_engine.cpp
    src/scenario.cpp
)

target_include_directories(qft_simtrade PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 严格单向依赖：模拟交易层只用领域类型与 core 定点/时间，不引入 engine / DuckDB / CTP。
target_link_libraries(qft_simtrade PUBLIC qft_domain qft_core)
