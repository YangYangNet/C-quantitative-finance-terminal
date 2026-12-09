# qfterm UI 原型：只依赖 Qt Widgets，不链接业务库。
#
# 目的：把 docs/subsystems/ui.md 的视觉令牌与布局规格跑成真窗口，
# 用 --shot 离屏渲染做评审与截图回归。它不连行情、不连 CTP、不写库，
# 因此可以随手构建、随手删，不进入发布产物。
add_executable(qfterm_proto proto_main.cpp theme.cpp)

target_link_libraries(qfterm_proto PRIVATE Qt6::Widgets)

set(_qft_proto_dir "${CMAKE_BINARY_DIR}/apps/desktop/prototype")
set_target_properties(qfterm_proto PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${_qft_proto_dir}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_qft_proto_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_qft_proto_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${_qft_proto_dir}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${_qft_proto_dir}"
)

include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_qt_runtime(qfterm_proto Core Gui Widgets)

# --shot 走 QT_QPA_PLATFORM=offscreen，而共用部署函数只拷 qwindows。
# 少了这个插件，离屏截图会直接 "This application failed to start"。
if(WIN32 AND QT6_INSTALL_PREFIX AND EXISTS "${QT6_INSTALL_PREFIX}/plugins/platforms/qoffscreen.dll")
  add_custom_command(TARGET qfterm_proto POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${QT6_INSTALL_PREFIX}/plugins/platforms/qoffscreen.dll"
            "$<TARGET_FILE_DIR:qfterm_proto>/platforms/qoffscreen.dll"
    VERBATIM
  )
endif()
