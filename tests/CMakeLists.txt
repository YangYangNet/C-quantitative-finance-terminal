find_package(GTest CONFIG REQUIRED)

include(GoogleTest)

add_executable(qft_smoke_tests smoke_test.cpp)
target_compile_definitions(qft_smoke_tests PRIVATE QFT_VERSION=\"${PROJECT_VERSION}-m0\")
target_link_libraries(qft_smoke_tests PRIVATE GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_smoke_tests)

add_executable(qft_core_tests
    test_result.cpp
    test_decimal.cpp
    test_money.cpp
    test_time.cpp
    test_config.cpp
    test_log.cpp
)
target_link_libraries(qft_core_tests PRIVATE qft_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(qft_core_tests)
