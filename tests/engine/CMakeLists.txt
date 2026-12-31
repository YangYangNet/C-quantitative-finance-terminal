add_executable(qft_engine_tests ledger_test.cpp)
target_link_libraries(qft_engine_tests PRIVATE qft_engine GTest::gtest_main)
add_test(NAME EngineUnit COMMAND qft_engine_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
