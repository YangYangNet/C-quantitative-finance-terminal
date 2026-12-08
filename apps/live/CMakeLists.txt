set(CMAKE_AUTOMOC ON)

add_executable(qft_live main.cpp ctp_main.cpp)
set_target_properties(qft_live PROPERTIES OUTPUT_NAME qft-live)
# CLI 自己用 QCoreApplication/QTimer，Qt 头文件路径要显式声明。
target_link_libraries(qft_live PRIVATE qft_market_ws qft_market qft_market_ctp qft_core
                      qft_storage Qt6::Core Qt6::Network)
if(TARGET qft_market_ctp_sdk)
    target_link_libraries(qft_live PRIVATE qft_market_ctp_sdk)
endif()

# DLL 放到 exe 旁边，避免启动时找不到 DuckDB / Qt Network。
if(WIN32 AND TARGET duckdb)
    get_target_property(_qft_live_duckdb_type duckdb TYPE)
    if(NOT _qft_live_duckdb_type STREQUAL "STATIC_LIBRARY")
        add_custom_command(TARGET qft_live POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:duckdb>" "$<TARGET_FILE_DIR:qft_live>")
    endif()
endif()

# qft-live 是直接给用户的命令行程序：不能要求用户先设 QT_ROOT/PATH。
include("${CMAKE_SOURCE_DIR}/cmake/qft_deploy.cmake")
qft_deploy_qt_runtime(qft_live Core Network)
