# 把所有 Qt 可执行目标共用的 Windows 运行时部署逻辑收在一处：
# 按当前构建配置拷贝真实链接的 DLL（Debug 用 Qt6Cored.dll，Release 用 Qt6Core.dll），
# 并带上按需加载的插件，避免用户手动改 PATH。
# 注意：Qt DLL 放到 exe 旁后，插件前缀也变成 exe 目录；漏拷 tls 会让
# QSslSocket 报 "No functional TLS backend was found"，wss 直接连不上。
# 把非静态链接依赖的真实 DLL 拷到 exe 旁：gtest_discover_tests 在构建期
# 启动测试 exe，缺 DLL 会直接让测试发现阶段失败（Qt/DuckDB 已踩过）。
function(qft_deploy_linked_runtime target)
  if(NOT WIN32)
    return()
  endif()
  foreach(_dep IN LISTS ARGN)
    if(NOT TARGET ${_dep})
      continue()
    endif()
    get_target_property(_kind ${_dep} TYPE)
    if(_kind STREQUAL "STATIC_LIBRARY" OR _kind STREQUAL "INTERFACE_LIBRARY")
      continue()
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
              "$<TARGET_FILE:${_dep}>" "$<TARGET_FILE_DIR:${target}>"
      VERBATIM
    )
  endforeach()
endfunction()

function(qft_deploy_qt_runtime target)
  if(NOT WIN32 OR NOT QT6_INSTALL_PREFIX)
    return()
  endif()

  foreach(_module IN LISTS ARGN)
    if(TARGET Qt6::${_module})
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:Qt6::${_module}>" "$<TARGET_FILE_DIR:${target}>"
        VERBATIM
      )
    endif()
  endforeach()

  if(EXISTS "${QT6_INSTALL_PREFIX}/plugins/platforms/qwindowsd.dll")
    set(_qft_qwindows "qwindows$<$<CONFIG:Debug>:d>.dll")
  else()
    set(_qft_qwindows "qwindows.dll")
  endif()
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/platforms"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${QT6_INSTALL_PREFIX}/plugins/platforms/${_qft_qwindows}"
            "$<TARGET_FILE_DIR:${target}>/platforms/${_qft_qwindows}"
    VERBATIM
  )

  # tls 里同时有 Debug/Release 后端（qschannelbackendd.dll / qschannelbackend.dll），
  # 整目录拷贝即可按配置加载；networkinformation 供 QNetworkInformation 使用。
  foreach(_plugin_dir styles imageformats tls networkinformation)
    set(_plugin_src "${QT6_INSTALL_PREFIX}/plugins/${_plugin_dir}")
    if(EXISTS "${_plugin_src}")
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/${_plugin_dir}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
                "${_plugin_src}" "$<TARGET_FILE_DIR:${target}>/${_plugin_dir}"
        VERBATIM
      )
    endif()
  endforeach()
endfunction()
