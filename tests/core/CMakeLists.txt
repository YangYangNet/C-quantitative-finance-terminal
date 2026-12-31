add_executable(qft_core_tests decimal_test.cpp clock_test.cpp config_test.cpp)
target_link_libraries(qft_core_tests PRIVATE qft_core GTest::gtest_main)
add_test(NAME CoreUnit COMMAND qft_core_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
