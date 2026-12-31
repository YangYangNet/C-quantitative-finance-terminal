find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(qft-desktop
  src/main.cpp
  src/main_window.cpp
  src/main_window.hpp
  src/sandbox_worker.cpp
  src/sandbox_worker.hpp
  src/candle_chart.cpp
  src/candle_chart.hpp
  src/events.hpp
)
set_target_properties(qft-desktop PROPERTIES WIN32_EXECUTABLE TRUE)

target_link_libraries(qft-desktop PRIVATE
  qft_core
  qft_market
  qft_engine
  qft_strategy
  Qt6::Core
  Qt6::Gui
  Qt6::Widgets
)
