# ADR-039 机器判据：Python 离线参考回测必须与 qft-cli 逐字段对拍，
# 且证明研究层没有改动数据湖（目录指纹比对在 golden.py 内完成）。
if(NOT DEFINED PYTHON_EXE OR NOT DEFINED CLI_EXE OR NOT DEFINED RESEARCH_DIR OR NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "缺少 -DPYTHON_EXE / -DCLI_EXE / -DRESEARCH_DIR / -DWORK_DIR")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENV{PYTHONPATH} "${RESEARCH_DIR}")

execute_process(
  COMMAND "${PYTHON_EXE}" -m qft_research.golden
          --cli "${CLI_EXE}" --work "${WORK_DIR}"
  RESULT_VARIABLE golden_code
  OUTPUT_VARIABLE golden_out
  ERROR_VARIABLE golden_err
  WORKING_DIRECTORY "${WORK_DIR}"
  TIMEOUT 120)
if(NOT "${golden_code}" STREQUAL "0")
  message(FATAL_ERROR "Research 黄金对拍失败 code=${golden_code}\nstdout=${golden_out}\nstderr=${golden_err}")
endif()

if(NOT "${golden_out}" MATCHES "RESEARCH-GOLDEN trades=[0-9]+ metrics_keys=[0-9]+ lake_files=[0-9]+ read_only=ok")
  message(FATAL_ERROR "没有输出黄金对拍汇总行：${golden_out}")
endif()
message(STATUS "${golden_out}")
