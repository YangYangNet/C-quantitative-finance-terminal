# 端到端判据：qft-trade 用 sim 剧本写一本真审计库，qfterm 的只读投影必须
# 从那本库里读出订单与成交。它挡住"界面永远空表"和"界面用假数据"两种退化。
#
# 不复用固定 DB 路径：多条链的 ctest 不能并行，但同一条链内也可能有残留
# WAL，随机后缀让用例彼此独立。
if(NOT DEFINED TRADE_EXE OR NOT DEFINED TERM_EXE)
  message(FATAL_ERROR "缺少 -DTRADE_EXE / -DTERM_EXE")
endif()

string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef _suffix)
set(_db "${CMAKE_CURRENT_BINARY_DIR}/audit-dump-${_suffix}.db")

execute_process(
  COMMAND "${TRADE_EXE}" --feed sim --db "${_db}"
  RESULT_VARIABLE trade_code
  OUTPUT_VARIABLE trade_out
  ERROR_VARIABLE trade_err
  TIMEOUT 30)
if(NOT "${trade_code}" STREQUAL "0")
  message(FATAL_ERROR "qft-trade sim 失败 code=${trade_code} err=${trade_err}")
endif()

execute_process(
  COMMAND "${TERM_EXE}" --audit-dump --audit-db "${_db}"
  RESULT_VARIABLE dump_code
  OUTPUT_VARIABLE dump_out
  ERROR_VARIABLE dump_err
  TIMEOUT 30)
if(NOT "${dump_code}" STREQUAL "0")
  message(FATAL_ERROR "qfterm --audit-dump 失败 code=${dump_code} err=${dump_err}")
endif()

if(NOT "${dump_out}" MATCHES "AUDIT-DUMP orders=[0-9]+ trades=[0-9]+")
  message(FATAL_ERROR "没有输出审计汇总行：${dump_out}")
endif()
string(REGEX MATCH "AUDIT-DUMP orders=([0-9]+)" _order_match "${dump_out}")
if(NOT CMAKE_MATCH_1 GREATER 0)
  message(FATAL_ERROR "桌面端没读到 sim 账本里的订单：${dump_out}")
endif()
if(NOT "${dump_out}" MATCHES "ORDER\\|")
  message(FATAL_ERROR "委托表没有真实订单行：${dump_out}")
endif()
if(NOT "${dump_out}" MATCHES "\\|rb2610\\|")
  message(FATAL_ERROR "委托表没有显示合约代码，仍是内部数字 id：${dump_out}")
endif()
if(NOT "${dump_out}" MATCHES "TRADE\\|")
  message(FATAL_ERROR "成交表没有真实成交行：${dump_out}")
endif()

# 缺库是正常空态，不是错误：自检仍应 exit 0 并明确说明没找到库。
set(_missing "${_db}-missing")
execute_process(
  COMMAND "${TERM_EXE}" --audit-dump --audit-db "${_missing}"
  RESULT_VARIABLE missing_code
  OUTPUT_VARIABLE missing_out
  ERROR_VARIABLE missing_err
  TIMEOUT 30)
if(NOT "${missing_code}" STREQUAL "0")
  message(FATAL_ERROR "缺失审计库时 --audit-dump 不应报错 code=${missing_code}")
endif()
string(REGEX MATCH "AUDIT-DUMP orders=([0-9]+)" _missing_match "${missing_out}")
if(NOT "${CMAKE_MATCH_1}" STREQUAL "0")
  message(FATAL_ERROR "缺失审计库没有返回空快照：${missing_out}")
endif()
if(NOT "${missing_out}" MATCHES "warning=")
  message(FATAL_ERROR "缺失审计库没有给出显式告警：${missing_out}")
endif()

file(REMOVE "${_db}" "${_db}-wal" "${_db}-shm")
