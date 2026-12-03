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

# ---------------------------------------------------------------------------
# Build targets
# ---------------------------------------------------------------------------
add_subdirectory(apps/desktop)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
