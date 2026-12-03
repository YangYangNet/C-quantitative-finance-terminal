find_package(GTest CONFIG REQUIRED)

add_executable(qft_smoke_tests smoke_test.cpp)
target_compile_definitions(qft_smoke_tests PRIVATE QFT_VERSION=\"${PROJECT_VERSION}-m0\")
target_link_libraries(qft_smoke_tests PRIVATE GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(qft_smoke_tests)
