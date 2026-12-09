# 运行一个命令并断言它的退出码。
#
# 为什么需要它：CTest 的 WILL_FAIL 只能表达"非零即失败"，分不清"退出码 2（参数/
# 状态错）"和"退出码 3（严格模式判定撤单未确认）"。交易侧已经用退出码区分
# 失败原因，这里必须能精确断言，否则用例挡不住"退错了码也算过"。
#
# 用法：
#   cmake -DEXE=<可执行路径> "-DARGS=<分号分隔的参数列表>" -DEXPECT=<期望退出码>
#         -P check_exit_code.cmake
if(NOT DEFINED EXE)
  message(FATAL_ERROR "缺少 -DEXE=<可执行路径>")
endif()
if(NOT DEFINED ARGS)
  set(ARGS "")
endif()
if(NOT DEFINED EXPECT)
  set(EXPECT 0)
endif()

# TIMEOUT 必须写在脚本内部：CTest 的 TIMEOUT 只约束外层 cmake -P，exe 挂住时
# 外层会一直等；这里给子进程封顶 30 秒，失败时 RESULT_VARIABLE 是非数字字符串。
execute_process(
  COMMAND "${EXE}" ${ARGS}
  RESULT_VARIABLE code
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  TIMEOUT 30)
if(NOT "${code}" MATCHES "^[0-9]+$")
  message(FATAL_ERROR "子进程未正常退出（超时/信号），result=${code}")
endif()
message(STATUS "exit=${code}")
if(out)
  message(STATUS "${out}")
endif()
if(err)
  message(STATUS "${err}")
endif()
if(NOT code EQUAL EXPECT)
  message(FATAL_ERROR "期望退出码 ${EXPECT}，实际 ${code}")
endif()

# 可选：同时断言输出文本。不要改用 CTest 的 WILL_FAIL + FAIL_REGULAR_EXPRESSION：
# 实测在退出码非 0 时，那种组合无论提示文本是否出现都会 PASS，等于没有断言。
if(DEFINED REGEX AND NOT "${REGEX}" STREQUAL "")
  set(_all_output "${out}${err}")
  if(NOT _all_output MATCHES "${REGEX}")
    message(FATAL_ERROR "输出未匹配：${REGEX}\n实际输出：${_all_output}")
  endif()
endif()
