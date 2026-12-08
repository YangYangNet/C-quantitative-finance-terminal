cmake_minimum_required(VERSION 3.28)

project(qfterm
    VERSION 0.1.0
    DESCRIPTION "C quantitative finance terminal"
    LANGUAGES CXX
)

# ---------------------------------------------------------------------------
# Language: C++23, no compiler extensions. One warning policy for every target.
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC interprets source as GBK unless told otherwise; /utf-8 keeps Chinese
# comments and string literals byte-for-byte as UTF-8. /WX makes every target
# honour the engineering doc's "warnings are errors" rule.
if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /WX)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # Release 也要出 PDB：交易终端 7x24 跑在无人值守机器上，崩了只有地址没有
    # 行号等于没法定位。/Zi 而不是 /ZI（/ZI 是 Edit&Continue，与优化共存有坑）。
    # 链接侧 /DEBUG 会隐含打开 /INCREMENTAL，必须显式关掉，否则链接变慢还留 .ilk；
    # 同时补回 /OPT:REF /OPT:ICF，否则 /DEBUG 会让这两项优化失效（产物虚胖）。
    add_compile_options($<$<CONFIG:Release>:/Zi>)
    # 每个链接选项各自一个生成表达式：把多个选项塞进同一条含空格的表达式里，
    # CMake 生成命令行时按空白切分，会把闭合的 '>' 留在最后一个选项后面
    # （link.exe 报 LNK1117 "OPT:ICF>" 语法错误）。
    add_link_options($<$<CONFIG:Release>:/DEBUG>
                     $<$<CONFIG:Release>:/INCREMENTAL:NO>
                     $<$<CONFIG:Release>:/OPT:REF>
                     $<$<CONFIG:Release>:/OPT:ICF>)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

# ---------------------------------------------------------------------------
# Single source of truth for the version: project(VERSION) -> generated header.
# ---------------------------------------------------------------------------
set(QFT_BUILD_LABEL "m0")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/libs/core/include/qft/core/version.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/qft/core/version.hpp"
    @ONLY
)

# ---------------------------------------------------------------------------
# Dependencies. Qt is only needed by the desktop app; qft-cli and the tests
# must build without it.
# ---------------------------------------------------------------------------
option(QFT_BUILD_DESKTOP "Build the Qt desktop application (qfterm)" ON)
option(QFT_BUILD_CTP_SDK "Build the real CTP adapter (requires vendor SDK)" OFF)
set(QFT_CTP_SDK_ROOT "" CACHE PATH "CTP SDK root with ThostFtdcMdApi.h and thostmduserapi_se.lib")

find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)
find_package(DuckDB CONFIG QUIET)
if(NOT DuckDB_FOUND)
    find_package(duckdb CONFIG REQUIRED)
endif()

# ---------------------------------------------------------------------------
# ABI guard: MSVC's /MD (Release) and /MDd (Debug) runtimes are not compatible
# across a DLL boundary. A hand-written DuckDBConfig that only ships the
# official Release duckdb.dll must never be used to build the Debug preset --
# it silently links and then crashes inside ctest. vcpkg installs both
# configurations, so require a configuration-specific imported location.
# ---------------------------------------------------------------------------
function(qft_assert_duckdb_config target_name)
  if(NOT TARGET "${target_name}")
    return()
  endif()
  # 多配置生成器（Visual Studio / Xcode）在 configure 期没有 CMAKE_BUILD_TYPE，
  # 导入目标会带 IMPORTED_LOCATION_DEBUG/RELEASE 全套；实际配置在 build 期选择。
  # 这里直接放行，避免用 CMAKE_BUILD_TYPE="" 查 _IMPORTED_LOCATION_ 误报 FATAL。
  if(CMAKE_CONFIGURATION_TYPES)
    return()
  endif()
  get_target_property(_qft_imported "${target_name}" IMPORTED)
  if(NOT _qft_imported)
    return()  # built in-tree: no ABI ambiguity
  endif()
  string(TOUPPER "${CMAKE_BUILD_TYPE}" _qft_config)
  get_target_property(_qft_location "${target_name}" IMPORTED_LOCATION_${_qft_config})
  get_target_property(_qft_implib "${target_name}" IMPORTED_IMPLIB_${_qft_config})
  if(NOT _qft_location AND NOT _qft_implib)
    get_target_property(_qft_location "${target_name}" IMPORTED_LOCATION)
    get_target_property(_qft_implib "${target_name}" IMPORTED_IMPLIB)
    message(FATAL_ERROR
      "DuckDB 目标 ${target_name} 没有 ${CMAKE_BUILD_TYPE} 专用库"
      "（找到的只有：${_qft_location} ${_qft_implib}）。\n"
      "MSVC 的 /MD 与 /MDd 不能混用：用只有 Release 的官方预编译 DLL 构建 Debug "
      "会在运行时崩溃。请让 VCPKG_ROOT 指向包含 duckdb 的 vcpkg（本项目基线 "
      "aa51188912cc6622d21fef9663697914f94e2855），删除 build/${CMAKE_BUILD_TYPE}"
      " 的 CMakeCache.txt 后重新 configure；不要把 D:/DuckDB 之类的目录放进 "
      "CMAKE_PREFIX_PATH。")
  endif()
endfunction()

if(TARGET duckdb)
  qft_assert_duckdb_config(duckdb)
elseif(TARGET duckdb::duckdb)
  qft_assert_duckdb_config(duckdb::duckdb)
elseif(TARGET duckdb_static)
  qft_assert_duckdb_config(duckdb_static)
elseif(TARGET duckdb::duckdb_static)
  qft_assert_duckdb_config(duckdb::duckdb_static)
endif()

if(QFT_BUILD_DESKTOP)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Widgets Svg Concurrent)
endif()

# ---------------------------------------------------------------------------
# Build targets
# ---------------------------------------------------------------------------
add_subdirectory(libs/core)
# 领域层：core ← domain ← {engine, simtrade, storage, trade_ctp}，单向依赖。
add_subdirectory(libs/domain)
add_subdirectory(libs/simtrade)
add_subdirectory(libs/trade_ctp)
option(QFT_BUILD_TRADE_CTP_SDK "Build the optional CTP trader SDK session adapter" OFF)
# CI 用桩头/桩库编译并测试会话层；桩不连接柜台，不能当实盘联调证据。
option(QFT_CTP_SDK_STUB "Use the in-repo CTP trader API test stub" OFF)
add_subdirectory(libs/trade_ctp_sdk)
add_subdirectory(libs/indicators)
add_subdirectory(storage)
add_subdirectory(libs/engine)
add_subdirectory(libs/market)
add_subdirectory(libs/market_ctp)
if(QFT_BUILD_CTP_SDK)
    add_subdirectory(libs/market_ctp_sdk)
endif()
if(QFT_BUILD_DESKTOP)
    add_subdirectory(libs/market_ws)
    add_subdirectory(apps/desktop)
    add_subdirectory(apps/live)
endif()
add_subdirectory(apps/cli)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install / deploy
# ---------------------------------------------------------------------------
include(GNUInstallDirs)

set(_qft_install_targets qft_cli qft_core qft_domain qft_simtrade qft_trade_ctp qft_indicators
                        qft_storage qft_engine qft_market qft_market_ctp)
if(QFT_BUILD_CTP_SDK)
    list(APPEND _qft_install_targets qft_market_ctp_sdk)
endif()
if(QFT_BUILD_DESKTOP)
    list(APPEND _qft_install_targets qft_live qft_market_ws)
endif()
if(QFT_BUILD_DESKTOP)
    list(APPEND _qft_install_targets qfterm)
endif()
install(TARGETS ${_qft_install_targets}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY libs/core/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/domain/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/simtrade/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/trade_ctp/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/indicators/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY storage/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/engine/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/market/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY libs/market_ctp/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(QFT_BUILD_CTP_SDK)
    install(DIRECTORY libs/market_ctp_sdk/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
if(QFT_BUILD_DESKTOP)
    install(DIRECTORY libs/market_ws/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/qft/core/version.hpp"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/qft/core)
install(FILES config/config.toml DESTINATION ${CMAKE_INSTALL_DATADIR}/qfterm)

if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_install_duckdb_type duckdb TYPE)
    if(NOT _qft_install_duckdb_type STREQUAL "STATIC_LIBRARY")
        install(FILES "$<TARGET_FILE:duckdb>" DESTINATION ${CMAKE_INSTALL_BINDIR} OPTIONAL)
    endif()
endif()

if(WIN32 AND QFT_BUILD_DESKTOP AND QT6_INSTALL_PREFIX)
    # 发布包只带 Release 运行时：Debug DLL 依赖 VCRUNTIME140D.dll，不随系统分发。
    foreach(_module Core Gui Widgets Network Svg SvgWidgets)
        install(FILES "${QT6_INSTALL_PREFIX}/bin/Qt6${_module}.dll"
                DESTINATION ${CMAKE_INSTALL_BINDIR} OPTIONAL)
    endforeach()
    # 只装 release 插件；按文件名列出，避免把 qwindowsd.dll 等 debug 插件带进发布包。
    foreach(_plugin platforms/qwindows.dll platforms/qminimal.dll platforms/qoffscreen.dll
                    platforms/qdirect2d.dll styles/qmodernwindowsstyle.dll
                    imageformats/qgif.dll imageformats/qico.dll imageformats/qjpeg.dll
                    imageformats/qsvg.dll)
        get_filename_component(_plugin_dir "${_plugin}" DIRECTORY)
        install(FILES "${QT6_INSTALL_PREFIX}/plugins/${_plugin}"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/${_plugin_dir} OPTIONAL)
    endforeach()
endif()
