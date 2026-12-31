find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup(REQUIRES 6.5)

# Windows 可执行文件图标资源（来自 assets/icons/app.ico）。
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc"
  "IDI_APP_ICON ICON \"${CMAKE_SOURCE_DIR}/assets/icons/app.ico\"\n")

qt_add_executable(qft-desktop
  src/main.cpp
  src/main_window.cpp
  src/main_window.hpp
  src/sandbox_worker.cpp
  src/sandbox_worker.hpp
  src/candle_chart.cpp
  src/candle_chart.hpp
  src/command_palette.cpp
  src/command_palette.hpp
  src/equity_curve.cpp
  src/equity_curve.hpp
  src/icons.cpp
  src/icons.hpp
  src/instrument_picker.cpp
  src/instrument_picker.hpp
  src/personal_center.cpp
  src/personal_center.hpp
  src/toast.cpp
  src/toast.hpp
  src/events.hpp
  "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc"
)
set_target_properties(qft-desktop PROPERTIES WIN32_EXECUTABLE TRUE)

# 运行时窗口图标嵌入资源（QIcon(":/icons/app.ico")）。
qt_add_resources(qft-desktop "app_icons"
  PREFIX "/"
  BASE "${CMAKE_SOURCE_DIR}/assets"
  FILES "${CMAKE_SOURCE_DIR}/assets/icons/app.ico"
)

target_link_libraries(qft-desktop PRIVATE
  qft_core
  qft_market
  qft_engine
  qft_strategy
  qft_storage
  qft_archive
  Qt6::Core
  Qt6::Gui
  Qt6::Widgets
)
if(WIN32)
  target_link_libraries(qft-desktop PRIVATE psapi)
endif()

# 构建后自动部署 Qt 运行时（LGPLv3 动态链接），使 exe 可直接双击启动。
if(WIN32)
  get_target_property(_qft_qmake Qt6::qmake IMPORTED_LOCATION)
  get_filename_component(_qft_qt_bin "${_qft_qmake}" DIRECTORY)
  find_program(QFT_WINDEPLOYQT windeployqt HINTS "${_qft_qt_bin}")
  if(QFT_WINDEPLOYQT)
    add_custom_command(TARGET qft-desktop POST_BUILD
      COMMAND "${QFT_WINDEPLOYQT}" --release --no-translations --no-system-d3d-compiler --no-opengl-sw
              --dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "$<TARGET_FILE:qft-desktop>"
      COMMENT "Deploying Qt runtime for qft-desktop")
  endif()
endif()
