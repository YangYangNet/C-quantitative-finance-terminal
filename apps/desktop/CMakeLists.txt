add_executable(qfterm main.cpp)

target_compile_definitions(qfterm PRIVATE QFT_VERSION=\"${PROJECT_VERSION}-m0\")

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
    # Only the modules we actually link, not every Qt6*.dll in the install tree.
    foreach(_module Core Gui Widgets Network Svg)
        set(_dll "${QT6_INSTALL_PREFIX}/bin/Qt6${_module}.dll")
        if(EXISTS "${_dll}")
            add_custom_command(TARGET qfterm POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                        "${_dll}" "$<TARGET_FILE_DIR:qfterm>"
                VERBATIM
            )
        endif()
    endforeach()
    add_custom_command(TARGET qfterm POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:qfterm>/platforms"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QT6_INSTALL_PREFIX}/plugins/platforms/qwindows.dll"
                "$<TARGET_FILE_DIR:qfterm>/platforms/qwindows.dll"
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
