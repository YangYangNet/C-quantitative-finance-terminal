find_package(Python3 COMPONENTS Interpreter)

if(Python3_Interpreter_FOUND)
  add_test(
    NAME Research.GoldenMatchesCppBacktest
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/research/tests/test_golden.py"
            "$<TARGET_FILE:qft-cli>")
  set_tests_properties(Research.GoldenMatchesCppBacktest PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/research")
  add_test(
    NAME Research.HoldoutAndStatistics
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/research/tests/test_research.py"
            "$<TARGET_FILE:qft-cli>")
  set_tests_properties(Research.HoldoutAndStatistics PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/research")
else()
  message(WARNING "未找到 Python3，跳过 Research.* 测试")
endif()
