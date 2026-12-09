# 工程实践

> 状态：设计基线 v0.1 · 一个人的项目，工程规范的作用是**让三个月后的你还认得出自己的代码**。

## 1. 仓库结构

```
qfterm/
├── CMakeLists.txt
├── CMakePresets.json
├── vcpkg.json
├── vcpkg-configuration.json
├── .clang-format
├── .clang-tidy
├── .gitignore
├── README.md
├── config/                     # qfterm.toml 等运行配置
├── docs/                       # 本设计文档
├── cmake/                      # 自定义 Find/宏
├── libs/
│   ├── core/                   # 定点数、时间、Result、日志、配置
│   ├── domain/                 # 领域类型与不变量
│   ├── simtrade/               # 模拟柜台（剧本/撮合/TraderPort），不依赖回测引擎
│   ├── indicators/             # 技术指标（纯函数）
│   └── util/                   # 字符串、编码、文件、哈希
├── engine/
│   ├── ports/                  # Clock/Feed/Broker/Dataset 接口
│   ├── core/                   # Engine、事件循环、快照
│   ├── execution/              # OMS、SimBroker
│   ├── risk/                   # RiskEngine
│   └── backtest/               # 回测撮合、统计、报告
├── feeds/{ctp,binance,replay}/ # 行情适配器
├── brokers/{paper,ctp,binance}/# 券商适配器
├── storage/                    # Parquet/DuckDB/SQLite 实现
├── strategy/                   # Strategy 接口、注册表
├── strategies/                 # 用户/示例策略（ma_cross）
├── sdk/include/qft/strategy/   # 策略作者只依赖这一层
├── apps/
│   ├── desktop/                # qfterm：main.cpp + ui/
│   └── cli/                    # qft-cli
├── tests/
│   ├── unit/
│   ├── integration/
│   ├── golden/                 # 黄金结果
│   └── bench/
├── third_party/ctp/{include,lib}/  # 手动放置，git 忽略大文件
└── scripts/                    # 构建、数据导入、发布
```

规则：

- `libs/` 不依赖 `engine/`、`storage/`、`apps/`；`engine/` 不依赖 `apps/`、`feeds/`、`brokers/`；依赖方向由 CMake 目标隔离（见 [架构 §9](../architecture/architecture.md#9-cmake-目标图)）。
- 每个目录一个 `CMakeLists.txt`，目标名 `qft_<模块>`（如 `qft_storage`、`qft_feed_ctp`）；公共头文件用 `target_include_directories(... PUBLIC include)`。
- 头文件用 `.hpp`，源文件 `.cpp`；不用 `.h`（避免与其他库混淆）。
- 可执行文件：桌面端 `qfterm.exe`（目标 `qfterm`），命令行 `qft-cli.exe`（目标 `qft_cli`，`OUTPUT_NAME qft-cli`）。

## 2. 构建

### 2.1 工具链

- Windows：MSVC 2022（v143）+ Ninja + CMake ≥ 3.28；备用 MinGW g++ 15（CI 不跑）。
- 编译器警告：`/W4 /permissive- /utf-8`（MSVC），`-Wall -Wextra -Wpedantic -Wconversion`（GCC/Clang）。
- **警告即错误**（`QFT_WERROR=ON` 默认开），第三方头文件用 `SYSTEM` 排除。
- C++23：MSVC `/std:c++latest`（v143 对 23 支持有限，遇到缺失特性降级到 20 并记录）；GCC `-std=c++23`。

### 2.2 Presets

```json
{
  "version": 6,
  "configurePresets": [
    {"name": "base", "hidden": true,
     "generator": "Ninja",
     "binaryDir": "${sourceDir}/build/${presetName}",
     "cacheVariables": {
       "CMAKE_TOOLCHAIN_FILE": "$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake",
       "CMAKE_EXPORT_COMPILE_COMMANDS": "ON"
     }},
    {"name": "debug",   "inherits": "base", "cacheVariables": {"CMAKE_BUILD_TYPE": "Debug"}},
    {"name": "release", "inherits": "base", "cacheVariables": {"CMAKE_BUILD_TYPE": "RelWithDebInfo"}},
    {"name": "asan",    "inherits": "debug", "cacheVariables": {"QFT_SANITIZE": "address;undefined"}}
  ],
  "buildPresets": [
    {"name": "debug", "configurePreset": "debug"},
    {"name": "release", "configurePreset": "release"}
  ],
  "testPresets": [
    {"name": "debug", "configurePreset": "debug", "output": {"outputOnFailure": true}}
  ]
}
```

日常：

```powershell
cmake --preset release
cmake --build --preset release
ctest --preset release
```

本项目只编 Release（ADR-035）：Debug 相关预设已全部删除，`/WX` 是全局
`add_compile_options`，Release 同样对告警致命。

交易 SDK（可选）单独用 `release-ctp` preset：`QFT_BUILD_TRADE_CTP_SDK=ON` +
`QFT_CTP_SDK_STUB=ON`，用仓库内桩头/桩库把会话层与 `qft-trade --feed ctp` 编进 CI。
桩不是厂商 SDK，桩测试通过不等于实盘联调通过。
若本机有 CTP 6.7.11 官方头，可在配置时设置 `QFT_CTP_HEADER_DIR`（或同名环境变量）
指向其 `include` 目录：CMake 会从 `ThostFtdcUserApiDataType.h` 生成金标，
`TradeCtpProtocolGolden.EveryConstantMatchesVendorHeaderMacro` 逐条对拍全部协议常量；
未设置时只跑仓库内的逐条 golden。该项为可选，CI 不依赖厂商头。

### 2.3 依赖

- `vcpkg.json` 用 manifest 模式，版本基线锁定（`builtin-baseline` 指向具体 commit）。
- 依赖清单（v1）：`fmt`、`spdlog`、`sqlite3`、`duckdb`、`openssl`、`nlohmann-json`、`gtest`、`benchmark`、`tomlplusplus`。网络用 Qt Network，不引 `asio`；Parquet 读写用 DuckDB 自带能力，不单独引 `parquet`。
- Qt 不走 vcpkg（体积大、构建久），用官方安装器 + `CMAKE_PREFIX_PATH`；CI 用 `jurplel/install-qt-action` 或 aqtinstall。
- 新增依赖的门槛：许可证兼容、维护活跃、能静态/动态链接、构建增量 < 30 秒；写入 ADR。

### 2.4 构建时间预算

| 目标 | 时间（i7-11370H，8 线程） |
|---|---|
| 全量干净构建（Debug） | ≤ 6 分钟（不含 Qt/vcpkg 首次安装） |
| 增量（改 1 个 .cpp） | ≤ 5 秒 |
| 增量（改 1 个公共头） | ≤ 30 秒 |
| 全量测试 | ≤ 2 分钟 |

超过预算时：拆分公共头、前置声明、PCH（仅对 Qt 头）、ccache/sccache。

## 3. 编码规范

基线：C++ Core Guidelines 的实用子集 + 以下约定。

### 3.1 命名

| 实体 | 风格 | 例 |
|---|---|---|
| 类型/类/结构 | `PascalCase` | `OrderBook`, `RiskEngine` |
| 函数/方法 | `snake_case` | `submit_order()`, `mark_to_market()` |
| 局部变量/参数 | `snake_case` | `order_id`, `bar` |
| 成员变量 | `snake_case_` | `cash_`, `positions_` |
| 常量/枚举值 | `PascalCase` 或 `kPascalCase` | `Side::Buy`, `kMaxDepth` |
| 宏 | `QFT_UPPER` | `QFT_REGISTER_STRATEGY` |
| 命名空间 | 小写 | `qft::engine` |
| 文件 | `snake_case.cpp/.hpp` | `bar_aggregator.cpp` |

### 3.2 硬性规则

- RAII：资源用 `unique_ptr`/`shared_ptr`（共享所有权要写理由）；禁止裸 `new/delete`。
- `const` 正确性：不修改的成员函数加 `const`，参数用 `const&`/`span`/`string_view`。
- 不用 C 风格数组、`malloc`、`printf`；用 `std::array`、`std::format`/`fmt`。
- 不用 `using namespace` 于头文件；源文件可有限使用。
- 异常只用于**不可恢复**错误（配置错误、编程错误）；业务错误用 `Result<T>`。
- 热路径（引擎回调、撮合）不抛异常、不做动态分配（预热）。
- 整数类型明确宽度（`int64_t`、`uint32_t`），禁止隐式窄化（`-Wconversion` 把守）。
- 时间统一 `Timestamp`（UTC ns），禁止裸 `int64_t` 传时间。
- 浮点只用于指标与统计；价格/数量/金额用定点类型。

### 3.3 格式与静态检查

- `.clang-format`：LLVM 基础，`ColumnLimit: 100`，`IndentWidth: 2`，指针左靠 `int* p`。
- `.clang-tidy` 启用：`bugprone-*`、`performance-*`、`modernize-*`、`readability-*`（部分禁用噪音规则）、`cppcoreguidelines-*`（子集）。
- CI 中 `clang-format --dry-run --Werror` 与 `clang-tidy` 必须通过；本地提供 `scripts/format.ps1`。

## 4. Git 工作流

- 主干开发：`main` 始终可构建、可测试；功能分支 `feat/<topic>`，修复 `fix/<topic>`，文档 `docs/<topic>`。
- 提交信息：Conventional Commits，中文正文可：
  ```
  feat(chart): 支持 100 万根 K 线 LOD 渲染
  fix(ctp): 夜盘日期使用 ActionDay
  docs(adr): 新增 ADR-015 关于图表方案
  ```
- 一个提交只做一件事；格式化与逻辑修改分开。
- 合并前：CI 绿 + 自查清单（见 §5）；squash merge 到 `main`，保留清晰历史。
- 标签：`v0.1.0` 语义化版本；`CHANGELOG.md` 由 `git-cliff` 生成。
- 不提交：构建产物、`data/`、`.env`、IDE 配置（`.vscode/` 可提交 `settings.json` 与 `launch.json` 模板）、大文件（> 5 MB 用 Git LFS 或外部存储）。

## 5. 代码评审清单

即使独自开发，合并前也按此自查（或让 AI 审）：

- [ ] 依赖方向正确（没有反向 include）
- [ ] 新逻辑有测试；修 bug 有回归测试
- [ ] 错误路径有处理，没有吞异常/忽略 `Result`
- [ ] 热路径没有分配/锁/IO
- [ ] 公共 API 有注释（`///`，说明前置条件与线程安全）
- [ ] 没有硬编码路径、密钥、魔数（常量有名字）
- [ ] 日志级别合适，不含敏感信息
- [ ] 文档/ADR 同步更新
- [ ] 性能敏感改动有 benchmark 对比

## 6. 测试

### 6.1 分层

| 层 | 范围 | 工具 | 目标 |
|---|---|---|---|
| 单元 | 定点数、解析、指标、状态机 | GoogleTest | 行覆盖 ≥ 80%（核心库） |
| 集成 | 回测全流程、存储读写、适配器 mock | GoogleTest + 临时目录 | 关键路径全覆盖 |
| 黄金 | 固定输入 → 固定输出哈希 | 自定义 | 每次改动必须一致或显式更新 |
| 基准 | 图表渲染、回测吞吐、查询 | Google Benchmark | 回归 > 20% 报警 |
| 模糊 | CSV/JSON/Parquet 解析、合约代码解析 | libFuzzer | 崩溃即失败 |

### 6.2 测试数据

- 合成数据优先（可复现、体积小）：`tests/data/synthetic/` 下生成器脚本 + 固定种子。
- 真实行情片段：仅放极小样本（< 1 MB），且确认许可允许；否则不入库。
- 临时目录用 `std::filesystem::temp_directory_path()/qft-test-<pid>`，测试结束清理。

### 6.3 不测试什么

- Qt 自带控件的行为；UI 只测 ViewModel 与自定义绘制逻辑（可用离屏渲染截图对比，M6 再做）。
- 第三方库内部；只测我们的适配层。

### 6.4 P0/P1 修复三件套（硬规矩）

每个 P0/P1 修复必须同时附带下面三件，**缺一件不算修完**：

1. **一条能复现原 bug 的用例**，且属于以下三者之一：
   - *穷举*：把状态空间或命令 × 状态空间一次走完（例：`tests/test_domain_order_matrix.cpp`
     的 132 格矩阵，每格判据写死，golden 表由文档推导而非照抄实现）；
   - *确定性*：顺序/竞态类问题必须有注入点，把"谁先跑"从概率变成必然
     （例：`TraderSdkAdapter::set_schedule_hook` 在临界窗口让等待线程读一次状态）；
   - *属性*：随机事件流的不变量断言（固定种子，失败必须可复现）。
2. **一条 ENSURE 或事件日志**：运行期守卫（`qft/core/guard.hpp`）或结构化事件日志，
   让线上第一次踩到就留下可检索的证据，而不是"偶发失败、无法复现"。
   守卫的条件必须是**运行时值**——写死 `false` 会被编译器当不可达分支删掉，等于没有守卫。
3. **一条变异测试条目**：在 `scripts/mutation-manifest.txt` 里登记这次修复守住的不变量，
   并让 `scripts/mutation-check.ps1` 跑通（该变异必须被指定用例抓住）。

三件套的价值：把"这次刚好读到了"变成"下次不读到也会被抓住"。

### 6.5 变异测试：怎么跑、什么时候跑

脚本用法：

```
mutation-check.ps1 -Preset release-ctp
mutation-check.ps1 -Only refresh_gap
```

每条变异 = 一次故意破坏 + 只跑指定用例；**用例必须失败**才算这条变异被抓住。
抓不住即报"测试没牙"并以非零码退出——这比 CI 全绿更重要：CI 绿只说明"当前实现没被破坏"，
变异测试才说明"测试能不能发现破坏"。

清单条目用 TAB 分隔（代码里 `||` 太常见，用 `|` 分隔会把 find 截断成语法错误）；
`find` 必须在文件里唯一出现，且必须**真正改变行为**——只改一半往往改不动语义，
那种"变异没生效"的假阴性比"测试没牙"更危险，它会让人误信测试有效。

改核心模块（状态机、风控、适配器、存储）后跑一遍；日常改文档或 UI 不用跑。
单轮约 3～5 分钟（每条变异都要重建），因此它不是 CI 每次都跑的门禁；每夜由
`.github/workflows/mutation-nightly.yml` 跑一轮（release-ctp），还原后再跑全量 ctest。

### 6.6 复审焦点清单：保证不漏读

脚本用法：

```
audit-review-points.ps1 -Base main
```

扫描本轮 diff，列出所有并发原语（原子量 / 条件变量 / 超时等待）、柜台请求、状态分支、
状态机入口、运行期守卫、定点金额与被吞掉的错误，生成"这轮必须人工确认的 N 个点"。
它不判断对错，只保证每个点都被列出来过一遍——把抽样阅读变成有边界、有清单的阅读。

### 6.7 运行期不变量登记表

ADR-038。守卫（`QFT_ENSURE`）失效时不会报错：条件写成 `if (false)` 被编译器折叠、被挪到恒真位置永不触发、被整行删掉——编译和测试都没有任何噪声。所以"仓库里有哪些守卫、每条有没有用例证明它真会触发"不能靠读代码确认。

登记表 `scripts/invariants.txt`，TAB 四列：

```text
tag	test	mutation	intent
cancel_on_terminal	Guard.cancel_on_terminal_Fires	cancel_terminal_guard	往终态单打撤单必须留证且进程继续
ready_publish_order	TradeCtpSdkSession.StateIsPublishedBeforeReadyBecomesVisible	ready_order	状态发布必须早于 ready 可见
```

- `tag`：必须与代码里 `QFT_ENSURE(cond, "tag")` 的第二个参数逐字相同。
- `test`：ctest 用例全名，必须真实存在并执行通过。
- `Guard.<tag>_Fires` 是**触发用例**，要求四断言齐全：记录数 +1、tag 精确匹配、degraded 置位、进程继续执行。只断言"没崩"不算数。
- 行为用例（非 `Guard.` 前缀，如 `TradeCtpSdkSession.*`）证明不了守卫被触发，因此 `mutation` 列必须填，至少由一条变异守住行为。

校验命令：

```
check-invariants.ps1 -Preset release-ctp -Base origin/main
```

三道：① 代码 tag 与登记表双向差集（硬失败）；② 每条用例实跑通过（硬失败）；③ diff 新增 `QFT_ENSURE` 但表没同步（只告警，不阻塞合并）。CI 在 release-ctp 构建之后跑它；`.github/workflows/mutation-nightly.yml` 每夜跑一轮变异测试。新增守卫的流程固定为：写守卫 → 写触发用例 → 登记一行 → 本地跑一次 `check-invariants.ps1`。

## 7. CI

GitHub Actions（或本地 `act`）：

```yaml
jobs:
  build-test:
    runs-on: windows-2022
    steps:
      - checkout
      - restore vcpkg cache (key: hash(vcpkg.json)+baseline)
      - install Qt 6.12 (aqtinstall, cache)
      - cmake --preset release && build
      - ctest --preset release
  lint:
    - clang-format check
    - clang-tidy (changed files)
    - markdown link check (docs/)
  sanitize:
    runs-on: ubuntu-24.04   # ASan/UBSan 在 Linux 上更成熟
    - cmake --preset asan && build && ctest
  coverage:
    - gcov/lcov，上传报告（仅 main 分支）
```

- 缓存命中时全流程 ≤ 15 分钟。
- 失败必须修复，不允许长期红；临时禁用某测试需在 PR 说明并开 issue。
- 发布：`v*` 标签触发打包（见 §10）。

## 8. 错误处理

```cpp
template <typename T>
class Result {
public:
  static Result ok(T value);
  static Result err(ErrorCode code, std::string message);
  [[nodiscard]] bool has_value() const;
  T& value();                 // 前置：has_value()
  const Error& error() const;
};
```

- 错误码枚举在 [领域模型 §10](../architecture/domain-model.md)，消息为人类可读、可本地化。
- 跨线程传递错误：`Result` 可拷贝，消息短（≤ 256 字符），详细上下文进日志。
- 不忽略 `[[nodiscard]]`；MSVC 下 `[[nodiscard]]` 违规视为警告（`/W4`）。
- 断言用于"不可能发生"的内部不变量（Debug 开启，Release 关闭）；用户输入错误不用断言。

## 9. 日志与可观测性

- `spdlog`，异步 logger，队列满时丢弃 `debug` 并计数。
- 级别：`trace`（逐 tick，仅调试）、`debug`、`info`（启动、连接、订单）、`warn`、`error`、`critical`。
- 格式：`2026-12-03 09:30:01.123 [engine] [info] order accepted id=... sym=rb2601`。
- 文件：`data/logs/qfterm-YYYYMMDD.log`，单文件 50 MB 轮转，保留 30 天。
- 审计日志单独文件（[执行与风控 §7](../subsystems/execution-risk.md)），不可与普通日志混用。
- 性能计数器：每 60 秒输出一行 `stats`（事件数、队列深度、内存、延迟分位），便于事后分析。
- 崩溃：捕获 `SEH`/`std::terminate`，写 minidump 到 `data/crash/`，**默认不上传**；下次启动提示用户。

## 10. 发布与打包

- 版本：`MAJOR.MINOR.PATCH`；`0.x` 期间 API 可变，`1.0` 后策略 SDK 保证兼容。
- 产物：
  - `qfterm-<ver>-win64-portable.zip`（含 exe、Qt DLL、VC runtime）。
  - `qfterm-<ver>-win64-setup.exe`（Inno Setup 或 WiX；可选，M7）。
- 打包用 CPack + `windeployqt`；排除调试符号（单独 `.pdb.zip`）。
- 安装包不包含 `data/`、日志、API key；首次启动引导选择数据目录。
- 代码签名：个人项目可暂缓；若分发，购买证书并签名（SmartScreen 警告会显著降低信任）。
- 回滚：保留上一个版本的 zip；数据 schema 升级必须向前兼容（旧版本能读新数据或明确拒绝）。

## 11. 安全

- 密钥：API key/密码存 Windows Credential Manager（`CredWrite`），配置只存引用；日志脱敏。
- 输入校验：所有外部数据（CSV、JSON、行情包）按不可信处理，长度/范围/编码检查；解析失败不崩溃。
- 依赖：每季度 `vcpkg upgrade` + 漏洞扫描（`osv-scanner`）；高危漏洞 1 周内升级。
- 网络：只连配置中的域名；TLS 校验开启，禁止 `-k`；代理可配置。
- 权限：不以管理员运行；数据目录 ACL 仅当前用户。
- 备份：见 [存储 §10](../subsystems/storage.md)。

## 12. 文档

- 本 `docs/` 是设计事实来源；代码变更影响设计时，**同一个 PR** 更新文档。
- ADR：每个重大决策一篇，模板见 [ADR](../reference/adr.md)；不删除旧 ADR，被取代时标注 `Superseded by ADR-0xx`。
- `README.md` 只放：是什么、怎么跑、文档地图；细节放 `docs/`。
- 变更日志：`CHANGELOG.md`，按 Keep a Changelog 格式。
- 图表：Mermaid 内嵌 Markdown（GitHub 可渲染）；复杂图用 draw.io 存 `docs/assets/`。

## 13. 时间预算（单人，10–15 h/周）

| 活动 | 占比 |
|---|---|
| 功能开发 | 60% |
| 测试与修 bug | 20% |
| 文档与 ADR | 10% |
| 调研与实验 | 10% |

每周固定 1 小时做"技术债清理"：升级依赖、补测试、删死代码、整理 TODO。不设"以后再说"清单——要么进 issue，要么删掉。

---

> 返回 [文档索引](../README.md)
