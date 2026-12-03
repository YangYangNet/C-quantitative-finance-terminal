# Windows / PowerShell 陷阱与工具链现状

## 2026-12-03 双引号里的反引号是转义符，会把文本写坏

- **现象**：用 `"`ts`"` 想输出行内代码 `ts`，结果写进文件的是制表符 + `s`。曾把 `docs/subsystems/storage.md` 的一行写坏。
- **原因**：PowerShell 双引号字符串中，反引号 `` ` `` 是转义前缀（`` `n ``、`` `t ``、`` `` ``），不是普通字符。
- **对策**：涉及反引号、`$`、`@` 的文本一律用单引号字符串（`'...'`），或直接用文件编辑工具写，或把脚本落盘成 `.py` 再执行。
- **范围**：Windows PowerShell 5.1 与 PowerShell 7 均如此。

## 2026-12-03 PowerShell 不支持 heredoc，`python - <<'PY'` 直接语法错误

- **现象**：`python - <<'PY' ... PY` 报 `The '<' operator is reserved for future use`。
- **原因**：`<<` 是 Bash 语法，PowerShell 没有 heredoc，`<` 在 PS 里保留给未来版本。
- **对策**：把脚本写成临时 `.py` 文件执行，完事删除；或 `python -c "..."` 用单引号包外层。
- **范围**：通用。

## 2026-12-03 控制台中文输出乱码（GBK）

- **现象**：`python scripts\check_docs_links.py` 或 `git` 的中文输出在 pwsh 里显示为乱码。
- **原因**：Windows 中文版控制台默认代码页 GBK（936），脚本按 UTF-8 输出。
- **对策**：不看输出、只看退出码：`python xxx.py | Out-Null; "exit=$LASTEXITCODE"`；需要看内容时让脚本把结果写进 UTF-8 文件，再用文件读取工具看。
- **范围**：Windows 11 中文版 + pwsh 7。

## 2026-12-03 管道会把 git 输出转成 CRLF，行尾统计得到假结果

- **现象**：`git show HEAD:file.md | python -c "..."` 统计出 187 个 `\r\n`，误以为仓库里存的是 CRLF；用 `git ls-files --eol` 却是 `i/lf w/lf`。
- **原因**：PowerShell 管道在进程间按文本行传递，输出时补 `CRLF`。
- **对策**：检查字节要用 `cmd /c "git show HEAD:file > tmp"` 落盘，再读文件；判定行尾优先用 `git ls-files --eol`。
- **范围**：PowerShell 管道的通用行为。

## 2026-12-03 `Add-Content` 追加中文到 ASCII 文件：显示乱码但字节正确

- **现象**：`Add-Content -Encoding UTF8` 往 `.gitignore` 追加中文注释后，`Get-Content` 显示乱码。
- **原因**：写入的是合法 UTF-8，控制台按 GBK 解码显示；不是文件损坏。
- **对策**：用字节层面确认（`python -c "print(open(p,'rb').read())"`）。另外注意原文件是 CRLF 时，追加行会是 LF，同一文件混合行尾；需要统一就用脚本整体重写。
- **范围**：通用。

## 2026-12-03 本机工具链现状（决定构建脚本怎么写）

| 组件 | 现状 | 注意 |
|---|---|---|
| Visual Studio | 2022 Community 17.14，MSVC 14.44.35207 | 主工具链，用 `-G "Visual Studio 17 2022"` 或 Ninja + MSVC 环境 |
| CMake | 4.1.1 | 满足 `cmake_minimum_required(VERSION 3.28)` |
| Ninja | **未安装** | 需 `winget install Ninja-build.Ninja` |
| clang++ / cl / conan | clang++ 与 conan 无；`cl` 需 VS 开发者环境才有 | 不要假设裸终端里能调 `cl` |
| MinGW g++ | 15.2，在 PATH 中 | 会与 MSVC 抢 `CMAKE_CXX_COMPILER`，配置时显式指定工具链 |
| vcpkg | 2025-09-03，位于 `D:\Visual Studio\vcpkg` | 需固定 baseline |
| Qt | 6.5.3，位于 `D:\Qt\6.5` | 目标版本 6.12 LTS，尚未安装 |

- **对策**：CMakePresets 里显式写 generator 与工具链，不依赖 PATH 里的默认编译器；CI 与本地用同一套 preset。
- **范围**：本机，2026-12-03 核实。

> 返回 [踩坑与关键信息](README.md)
