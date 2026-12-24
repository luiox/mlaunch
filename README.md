# mlaunch

`C++ + DuiLib + xmake` 实现的键盘启动器（Poner 的 C++ 重写版）。

## 目录结构

- `src/core/` — 纯 CRUD 核心：数据模型、JSON 持久化、备份轮转、journal、软删除/撤销。零 UI 依赖，可独立测试。
- `src/ui/` — DuiLib 界面层：窗口、列表控制器、搜索、对话框、图标、shell 服务实现。
- `tests/core_tests.cpp` — 核心测试（不链接 DuiLib/shell32，注入 fake 执行器）。
- `docs/` — 开发计划、功能清单、VB6 UI 参考截图。

## 构建

在较新的 Windows 上使用 MSVC（本地验证为 VS 2022，含 ATL、Windows SDK）和 xmake。以下以 PowerShell 为例。DuiLib 是独立仓库，不是 mlaunch 的子模块。默认构建和 CI 通过 luiox-repo 的包定义拉取 `xmake.lua` 锁定的 DuiLib 提交 `ef68c31`，包含 Win32 DPI、滚动布局和原生输入框修复。

```powershell
git submodule update --init --recursive
xmake f -y -p windows -a x64 -m release --runtimes=MD --winxp=n --duilib_src=
xmake build -y mlaunch
xmake run mlaunch
```

联调框架时将 `--duilib_src=` 换为 `--duilib_src=../DuiLib_DuiEditor`，直接使用该目录中的源码（包括本地未提交修改）。现代 x64 版需相应的 Visual C++ 运行库。

### x86 兼容构建（目标 XP SP3 至 Windows 11）

```powershell
.\tools\build_xp.ps1
# 可选：在开发机上使用真实 XP 32 位系统 DLL 副本核对导入表
python tools/check_xp_pe.py --system-dir D:\XP-SP3\System32 build/windows/x86/release/mlaunch.exe
```

脚本优先使用同级 DuiLib 源码，可用 `-DuiLibSource` 覆盖；没有同级目录时使用上述锁定包。它从 NuGet 下载并校验 YY-Thunks 1.2.3（也可传入 `-ThunksPackage` 指定本地包），将 XP 兼容对象链接到 x86 Release `/MT`，Windows 子系统版本设为 5.01。输出 `build/windows/x86/release/mlaunch.exe`。测试目标在此配置下关闭，恢复现代构建时重新执行上面的 x64 配置命令。

检查脚本需 Python 3.8+。退出码 0 表示未发现静态阻断项，1 表示有阻断项，2 表示证据不完整（例如缺少 XP DLL）。可重复使用 `--dep-dir` 补充其他依赖目录。静态结果不证明系统兼容；发布前需在真实目标系统或虚拟机上验证启动、中文输入、快捷键、Shell 图标与启动条目。旧 CPU 应具备 SSE2。

## 窗口操作

普通滚轮滚动分组，拖动分隔条、在分隔条上滚动或在分组栏按 Ctrl + 滚轮调整宽度。窄窗口自动收窄分组栏，放大后恢复偏好值。全局热键注册失败时不会启动隐藏或失焦隐藏。窗口位置保存在 `%LOCALAPPDATA%\nassistant\ui_state.ini`，位置相对显示器工作区记录，尺寸为 96 DPI 逻辑单位。

## 测试

```powershell
xmake build core_tests
xmake run core_tests
# 在 DuiLib_DuiEditor 仓库内单独执行：
# xmake build duilib_test
# xmake run duilib_test
```

## 依赖

- [DuiLib_DuiEditor](https://github.com/luiox/DuiLib_DuiEditor)（独立仓库或 xmake 包）— UI 框架
- [libca](https://github.com/luiox/libca)（submodule）— JSON 读写（`libca_json`）等基础库
- [micon](https://github.com/luiox/micon)（submodule）— 统一风格 SVG 图标库（顶栏图标资产）
- gtest — 测试框架

## 架构说明

`core` 与 `ui` 通过两个接口解耦：

- `core::LaunchExecutor` — 进程启动（UI 侧实现为 `ShellExecuteExW`，测试注入 fake）
- `core::ShortcutResolver` — `.lnk` 解析（UI 侧实现为 `IShellLinkW`，测试注入 fake）

数据文件：`launcher.v2.json`（数据）、`nassistant.settings.json`（设置）、
`backups/`（滚动备份 5 份 + 每日快照 30 份）、`operations.log`（操作 journal）。
