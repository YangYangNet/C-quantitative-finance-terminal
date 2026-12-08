# 从 CTP 6.7.11 官方 ThostFtdcUserApiDataType.h 抽取字符常量，生成可被单测
# 直接引用的头。仅在调用方显式给出 QFT_CTP_HEADER_DIR 时运行；这不是桩，
# 不会伪造协议值——宏找不到就配置失败，绝不静默跳过。
#
# 参数：QFT_CTP_HEADER（头文件全路径）、OUTPUT（生成头）、MACROS（宏名列表）。

if(NOT DEFINED QFT_CTP_HEADER OR NOT EXISTS "${QFT_CTP_HEADER}")
  message(FATAL_ERROR "QFT_CTP_HEADER 不存在：${QFT_CTP_HEADER}")
endif()
if(NOT DEFINED OUTPUT OR OUTPUT STREQUAL "")
  message(FATAL_ERROR "OUTPUT 未指定")
endif()
if(NOT DEFINED MACROS OR MACROS STREQUAL "")
  message(FATAL_ERROR "MACROS 未指定")
endif()

# CMake 的正则引擎不支持 [[:space:]]，这里用 [ \t]+。
file(STRINGS "${QFT_CTP_HEADER}" _define_lines REGEX "^#define[ \t]+THOST_FTDC_")

set(_generated "// 由 cmake/ctp_header_golden.cmake 从官方头生成，勿手改。\n")
string(APPEND _generated "#pragma once\n\n#include <string_view>\n\nnamespace qft::ctp_golden {\n")

foreach(_macro IN LISTS MACROS)
  set(_value "")
  foreach(_line IN LISTS _define_lines)
    if(_line MATCHES "^#define[ \t]+${_macro}[ \t]+'([^']+)'")
      set(_value "${CMAKE_MATCH_1}")
      break()
    endif()
  endforeach()
  if(_value STREQUAL "")
    message(FATAL_ERROR "官方头缺少宏或不是单字符定义：${_macro}")
  endif()
  string(APPEND _generated "inline constexpr std::string_view ${_macro} = \"${_value}\";\n")
endforeach()

string(APPEND _generated "}  // namespace qft::ctp_golden\n")
file(WRITE "${OUTPUT}" "${_generated}")
message(STATUS "CTP 协议 golden 已生成：${OUTPUT}")
