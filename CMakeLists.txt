cmake_minimum_required(VERSION 3.25)

project(qfterm
    VERSION 0.1.0
    DESCRIPTION "C quantitative finance terminal"
    LANGUAGES CXX
)

# ---------------------------------------------------------------------------
# Language: C++23, no compiler extensions
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC interprets source as GBK unless told otherwise; /utf-8 keeps Chinese
# comments and string literals byte-for-byte as UTF-8.
if(MSVC)
    add_compile_options(/utf-8)
endif()

# ---------------------------------------------------------------------------
# Qt (Widgets lives in Qt Base; Network and Svg are explicit components)
# ---------------------------------------------------------------------------
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Svg)
find_package(fmt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)

# ---------------------------------------------------------------------------
# Build targets
# ---------------------------------------------------------------------------
add_subdirectory(libs/core)
add_subdirectory(apps/desktop)
add_subdirectory(apps/cli)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install / deploy
# ---------------------------------------------------------------------------
include(GNUInstallDirs)

install(TARGETS qfterm qft_cli qft_core
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY libs/core/include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES config/config.toml DESTINATION ${CMAKE_INSTALL_DATADIR}/qfterm)

if(WIN32 AND QT6_INSTALL_PREFIX)
    # MSVC 套件同时有 Release/Debug 两套 DLL，install 目录两套都带上，
    # 这样 Debug 和 Release 的 exe 都能在相同安装目录运行。
    foreach(_module Core Gui Widgets Network Svg SvgWidgets)
        foreach(_suffix "" "d")
            install(FILES "${QT6_INSTALL_PREFIX}/bin/Qt6${_module}${_suffix}.dll"
                    DESTINATION ${CMAKE_INSTALL_BINDIR} OPTIONAL)
        endforeach()
    endforeach()
    foreach(_plugin_dir platforms styles imageformats)
        install(DIRECTORY "${QT6_INSTALL_PREFIX}/plugins/${_plugin_dir}/"
                DESTINATION ${CMAKE_INSTALL_BINDIR}/${_plugin_dir}
                FILES_MATCHING PATTERN "*.dll")
    endforeach()
endif()
