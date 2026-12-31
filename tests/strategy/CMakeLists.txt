add_executable(qft_strategy_tests params_test.cpp sandbox_test.cpp)
target_link_libraries(qft_strategy_tests PRIVATE qft_strategy GTest::gtest_main)
add_test(NAME StrategyUnit COMMAND qft_strategy_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
