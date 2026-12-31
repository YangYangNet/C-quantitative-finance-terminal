add_executable(qft_market_tests quote_test.cpp instrument_test.cpp history_test.cpp)
target_link_libraries(qft_market_tests PRIVATE qft_market GTest::gtest_main)
add_test(NAME MarketUnit COMMAND qft_market_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
