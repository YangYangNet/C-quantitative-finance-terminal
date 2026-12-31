add_executable(qft_storage_tests lake_test.cpp)
target_link_libraries(qft_storage_tests PRIVATE qft_storage GTest::gtest_main)
add_test(NAME StorageUnit COMMAND qft_storage_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
