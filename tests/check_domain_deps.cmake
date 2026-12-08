# CI 守卫：libs/domain/** 只允许 #include <qft/core/...> 与标准库。
# 依赖方向固定为 core ← domain ← {engine, storage, trade_ctp}，
# 出现 Qt / duckdb / Thost / qft/storage 就失败（domain-model.md §1 / ADR-026）。
set(QFT_DOMAIN_DIR "${QFT_SOURCE_DIR}/libs/domain")

file(GLOB_RECURSE qft_domain_sources
     "${QFT_DOMAIN_DIR}/include/*.hpp"
     "${QFT_DOMAIN_DIR}/src/*.cpp")

# 禁止项：Qt 的 Q 前缀头、duckdb、CTP 的 Thost 头、storage 的头。
set(qft_forbidden_patterns
    "#include[ \t]*<Q[A-Za-z]"       # Qt
    "#include[ \t]*\"Q[A-Za-z]"      # Qt 引号形式
    "#include[ \t]*<duckdb"          # duckdb
    "#include[ \t]*<Thost"           # CTP
    "#include[ \t]*<qft/storage/"    # storage
)
foreach(source_file IN LISTS qft_domain_sources)
  file(READ "${source_file}" source_text)
  foreach(pattern IN LISTS qft_forbidden_patterns)
    if(source_text MATCHES "${pattern}")
      string(REGEX MATCH "${pattern}.*" offending "${source_text}")
      message(FATAL_ERROR
        "领域层依赖越界: ${source_file} 命中 ${pattern}\n"
        "libs/domain 只能依赖 core 与标准库（ADR-026）。")
    endif()
  endforeach()
endforeach()

message(STATUS "Domain.DependencyBoundary: ${qft_domain_sources} 依赖检查通过")
