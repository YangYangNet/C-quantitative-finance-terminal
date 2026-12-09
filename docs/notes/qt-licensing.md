# Qt 许可与版本

## 2026-12-03 Qt Charts / Qt Graphs / Qt Data Visualization 不是 LGPL

- **现象**：设计图表面板时想直接用 `QtCharts`，翻 LICENSE 发现是 GPLv3 或商业许可。
- **原因**：这三个可视化模块不在 LGPL 范围内，只有 GPLv3 与商业授权两种选择；闭源分发用 GPLv3 就必须开源整个程序。
- **对策**：**不用**这三个模块，图表用 `QPainter` + LOD 自绘（见 [界面 §4](../subsystems/ui.md#7-图表视觉规范) 与 [ADR-015](../reference/adr.md)）；如果将来要开源，再评估 Qt Charts。
- **范围**：Qt 5.15 / 6.x。

## 2026-12-03 LGPLv3 动态链接的合规义务

- **现象**：担心"用了 Qt 就得开源"。
- **原因**：Qt Base/Widgets/Network/Svg 等是 LGPLv3，允许闭源使用，但有几个硬性条件。
- **对策**（发布前逐条核对）：
  1. **动态链接**，不静态链接 Qt；
  2. 允许用户**替换 Qt 库**（提供 DLL 目录，不锁死加载路径）；
  3. 随包附带 **LGPLv3 文本**与 Qt 版权声明；
  4. 修改过 Qt 源码的，必须公开修改部分（本项目不改）；
  5. 不把 Qt 静态库或目标文件混进自己的二进制。
- **范围**：Qt 6.12 LTS + LGPLv3。

## 2026-12-03 Qt 6.12 LTS 的时间线

- **现象**：本机装的是 6.5.3，不知道要不要等新版本。
- **原因**：Qt 6.5 是上一代 LTS（2023-04），6.12 是 2026-09-30 发布的 LTS，官方支持 5 年。
- **对策**：新项目直接上 6.12 LTS（MSVC 2022 64 位套件）；6.5 只用于"先把窗口跑起来"的过渡验证。CRA（欧盟网络弹性法案）合规窗口也在 2027 年，6.12 是能覆盖到的版本。
- **范围**：Qt 开源版 + 官方安装器。

## 2026-12-03 安装 Qt 用官方安装器，不要走 vcpkg

- **现象**：想用 vcpkg 统一管依赖，但 Qt 的 vcpkg 端口编译极慢、模块不全。
- **原因**：Qt 体积大、构建配置多（`qtbase` 之外还有大量可选模块），vcpkg 从源码构建一次要几十分钟到数小时。
- **对策**：Qt 用 Qt Online Installer 装到 `D:\Qt\6.12.x\msvc2022_64`，CMake 里用 `CMAKE_PREFIX_PATH` 指过去；其余依赖走 vcpkg manifest。
- **范围**：Windows + MSVC。

## 2026-12-09 Lucide 图标：ISC 许可与保留声明

- **现象**：v1.0 UI 引入 12 个 Lucide 线性图标（`apps/desktop/assets/icons/`），分发时要带上许可。
- **原因**：lucide-static v1.89.0 是 **ISC** 许可，可闭源商用，唯一义务是保留版权声明。
- **对策**：每个 SVG 首行自带上游 `@license ... ISC` 注释；另存 `LICENSE-lucide.txt` 原文，并由 `scripts/package-desktop.ps1` 复制进安装包的 `licenses/` 目录随分发落盘（卸载时清理）。ISC 与 Qt 的 LGPLv3 义务相互独立，不替代动态链接要求。
- **范围**：仅图标资产；字体仍用系统字体、不打包。

> 返回 [踩坑与关键信息](README.md)
