# live_feed_bridge.hpp 带 Q_OBJECT，moc 必须在这个目标上开启。
set(CMAKE_AUTOMOC ON)

add_executable(qfterm
    main.cpp
    candle_widget.cpp
    live_feed_bridge.cpp
    ui/icons.cpp
    ui/theme/theme.cpp
    ui/widgets/common.cpp
    ui/widgets/top_bar.cpp
    ui/widgets/chart_panel.cpp
    ui/widgets/watchlist_panel.cpp
    ui/widgets/trade_panel.cpp
    ui/widgets/audit_models.cpp
    ui/widgets/status_bar.cpp
    ui/widgets/bottom_dock.cpp
)

# ui/widgets/*.cpp 用 "ui/widgets/xxx.hpp" 这种从 apps/desktop 起算的路径，
# 把本目录加进 include 搜索路径（子目录里的同名相对路径解析不到）。
target_include_directories(qfterm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# 图标资源显式入构建：根 CMake 没调 qt_standard_project_setup()，不依赖 AUTORCC。
# qt_add_resources 是 Qt6CoreMacros 提供的，直接调用更稳。
file(GLOB QFT_UI_ICON_SVGS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/*.svg")
qt_add_resources(qfterm "ui_icons"
    PREFIX "/icons"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons"
    FILES ${QFT_UI_ICON_SVGS}
)

# qfterm loads config, reference data and bars directly from the M1 storage layer.
# Indicators are computed on the UI thread from the already-loaded bars.
# M4: BinancePort 由 LiveFeedBridge 持有，经 MarketDataPort 送 tick 与快照。
target_link_libraries(qfterm PRIVATE qft_core qft_indicators qft_storage qft_market qft_market_ws)

# qft_storage links DuckDB PRIVATE; the desktop exe still needs the DLL next to it.
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_desktop_duckdb_type duckdb TYPE)
    if(NOT _qft_desktop_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qfterm POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qfterm>"
            VERBATIM
        )
    endif()
endif()

# Qt headers dominate the incremental build (~4s on MSVC). Keep them in a PCH
# so touching main.cpp only recompiles the handful of lines that changed.
target_precompile_headers(qfterm PRIVATE
    <QApplication>
    <QLabel>
    <QMainWindow>
)

target_link_libraries(qfterm PRIVATE
    Qt6::Widgets
    Qt6::Network
    Qt6::Svg
    Qt6::Concurrent
)


# VS generators append a per-config subdir to the runtime output unless every
# config-specific variable is pinned. Keep the exe at:
#   build/<preset>/apps/desktop/qfterm.exe
set(_qft_exe_dir "${CMAKE_BINARY_DIR}/apps/desktop")
set_target_properties(qfterm PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${_qft_exe_dir}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_qft_exe_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_qft_exe_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${_qft_exe_dir}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${_qft_exe_dir}"
)

# Copy Qt runtime DLLs + the Windows platform plugin next to the exe so it
# launches from a plain shell without patching PATH.
# 与 qft-live 共用同一份部署函数，避免两边配置漂移。
include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_qt_runtime(qfterm Core Gui Widgets Network Svg)

# Visual Studio 调试：启动项目、工作目录与环境变量。
set_target_properties(qfterm PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VS_DEBUGGER_ENVIRONMENT "QT_QPA_PLATFORM=windows"
)
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT qfterm)

# UI 原型（docs/subsystems/ui.md 的可运行验证），不打进发布产物。
add_subdirectory(prototype)
