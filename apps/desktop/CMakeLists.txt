add_executable(qfterm main.cpp candle_widget.cpp)

# qfterm loads config, reference data and bars directly from the M1 storage layer.
# Indicators are computed on the UI thread from the already-loaded bars.
target_link_libraries(qfterm PRIVATE qft_core qft_indicators qft_storage)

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
if(WIN32 AND QT6_INSTALL_PREFIX)
    # 只拷实际链接的模块。Qt 的 MSVC 套件同时提供 Release (Qt6Widgets.dll) 和
    # Debug (Qt6Widgetsd.dll) 两套 DLL；用导入目标的 TARGET_FILE 让 CMake 按
    # 当前构建配置自动选对版本，避免 Debug exe 找不到 Release DLL。
    foreach(_target Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Svg)
        if(TARGET ${_target})
            add_custom_command(TARGET qfterm POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "$<TARGET_FILE:${_target}>" "$<TARGET_FILE_DIR:qfterm>"
                VERBATIM
            )
        endif()
    endforeach()
    # 平台插件同样有 Debug 变体 (qwindowsd.dll)，优先按配置选择；套件里没有
    # Debug 变体时（如 MinGW）退回 Release 插件。
    if(EXISTS "${QT6_INSTALL_PREFIX}/plugins/platforms/qwindowsd.dll")
        set(_qft_qwindows "qwindows$<$<CONFIG:Debug>:d>.dll")
    else()
        set(_qft_qwindows "qwindows.dll")
    endif()
    add_custom_command(TARGET qfterm POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:qfterm>/platforms"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QT6_INSTALL_PREFIX}/plugins/platforms/${_qft_qwindows}"
                "$<TARGET_FILE_DIR:qfterm>/platforms/${_qft_qwindows}"
        VERBATIM
    )
    # 这些插件在用到时才会加载；不拷贝会静默失效（图标、样式、剪贴板图片等）。
    foreach(_plugin_dir styles imageformats)
        set(_plugin_src "${QT6_INSTALL_PREFIX}/plugins/${_plugin_dir}")
        if(EXISTS "${_plugin_src}")
            add_custom_command(TARGET qfterm POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E make_directory
                        "$<TARGET_FILE_DIR:qfterm>/${_plugin_dir}"
                COMMAND "${CMAKE_COMMAND}" -E copy_directory
                        "${_plugin_src}" "$<TARGET_FILE_DIR:qfterm>/${_plugin_dir}"
                VERBATIM
            )
        endif()
    endforeach()
endif()

# Visual Studio 调试：启动项目、工作目录与环境变量。
set_target_properties(qfterm PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VS_DEBUGGER_ENVIRONMENT "QT_QPA_PLATFORM=windows"
)
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY VS_STARTUP_PROJECT qfterm)
