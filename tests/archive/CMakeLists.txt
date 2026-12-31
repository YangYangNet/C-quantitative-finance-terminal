add_executable(qft_archive_tests archive_test.cpp)
target_link_libraries(qft_archive_tests PRIVATE qft_archive GTest::gtest_main)
add_test(NAME ArchiveUnit COMMAND qft_archive_tests WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
