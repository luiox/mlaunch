# mlaunch

`C++ + DuiLib + xmake` 实现的键盘启动器（Poner 的 C++ 重写版）。

[下载 Windows x64 版](https://github.com/luiox/mlaunch/releases/latest) · [更新日志](CHANGELOG.md) · [参与贡献](CONTRIBUTING.md) · [反馈问题](https://github.com/luiox/mlaunch/issues/new/choose)

下载 `mlaunch-v版本号-windows-x64.zip`（不是 Source code），完整解压到固定目录后启动 `mlaunch.exe`。需要 x64 Visual C++ 运行库。升级前从菜单退出旧版，备份 `%LOCALAPPDATA%\nassistant`。发布包不含个人数据，不会自动搬迁配置。XP 构建仍属实验性，不在正式发布范围内。

## 便携路径与迁移

- **主菜单 → 路径转换 → 自动分析并转为相对路径**：先看改动清单，再确认转换。可在同一菜单勾选「新增、编辑或拖入时自动转相对路径」（默认关闭，不追溯已有条目）。
- 例如启动器位于 `D:\MyToolKit\mlaunch.exe`：`D:\MyToolKit\bin\a.exe` → `%rp%\bin\a.exe`；`D:\Tools\b.exe` → `%cr%Tools\b.exe`。`%cr%` 已含盘根反斜杠。旧写法 `%pr%` / `%rr%` 仍可用。
- 自动分析只处理目标、图标和工作目录，不改启动参数。跨盘、网络路径、网址、含变量或 `..` 的路径跳过。启动时参数里手写的变量仍会展开。可选择「转为绝对路径」按**当前**启动器位置展开；若不想下次编辑又转回，请同时关闭自动转换。
- **主菜单 → 导入数据**：支持 Poner 的 `Data.json` 和本程序导出的 v2 JSON。预览后可合并或覆盖，覆盖需要再次确认。合并时每个本机条目最多匹配一次。同组、同路径、同参数的多行按出现次序配对，v2 优先按 ID 匹配。旧版匹配项更新名称和次数，新版匹配项保留本机数据。**要完整恢复原来的布局，请先导出本机数据，再选择覆盖恢复。**
- 首次运行没有本地数据时，优先查找启动工作目录的 `Data.json`；工作目录既无旧数据也无 `Poner.cfg` 时，再查找程序所在目录。不会回写原版文件。已有本地数据不会被自动替换。
- 旧版 `Poner.cfg` 仅在缺少本地设置时读取，识别 `ExecuteHide` 和 `CurrentTab`（缺失时尝试 `ActivatedTab`）。可按分组 ID 或名称恢复，无法确定的数字页码不猜测，其他原版窗口参数不直接套用。新版正常退出会记住选中的普通分组。
- 本地数据仍在 `%LOCALAPPDATA%\nassistant`。批量转换、导入前分别保存 `backups\before-conversion.json`、`backups\before-import.json`，可通过导入恢复；同类操作会更新这份快照。移动程序不会自动搬迁配置，换电脑前请先导出。
- 选文件时也能选择 `.rdj`，只接受内容符合上述 JSON 结构的文本（UTF-8，或带 BOM 的 UTF-16）。未知格式不会覆盖数据，请改选原版 `Data.json`。未取得原版 `.rdj` 样本，不能保证支持其专有格式。旧版多个空白行按组内出现次序匹配，重复合并不会继续增加空行。

## 分组与外观

- 设置与条目编辑窗只从标题栏拖动，受屏幕工作区限制。条目编辑窗宽度跟随主窗（320–432 逻辑像素）。设置窗默认 584 × 416，左侧六页导航，宽度或高度不足时自动切到顶部。窗口位置和大小锁定在「窗口」页，顺序锁定在「行为」页。内容过高时可滚动，确定和取消保持在底部。右上角 × 或 Esc 取消；录制热键时 Esc 先取消录制。
- 新建分组时底下的列表暂停操作，Enter 确认，Esc 取消。空白项和导入预览保留原生系统对话框，按工作区居中排版。

- **设置 → 外观**：分组栏可放左侧或右侧。分隔条始终跟随鼠标，向项目列表一侧拖动就会加宽分组栏。开启「窗口吸附屏幕边缘」后，拖到距当前显示器工作区边缘 10 个逻辑像素内会贴边；继续拖动即可脱离，不改变窗口大小。锁定位置时不吸附。
- 在「设置 → 外观」可修改主窗口标题，留空恢复 Poner。标题最多 48 个 UTF-16 单元，过长时仅在标题栏省略显示。
- 字号可选 12、14、16，适用于主窗、搜索、条目编辑及设置窗口，系统弹窗沿用系统字号。配色可选经典、海蓝、青绿。主窗不透明度可选 80%、90%、100%；100% 使用普通不分层窗口。
- **设置 → 行为 → 悬停切组**：默认 0（关闭）。填入 100–1500 毫秒，例如 350，在激活窗口的另一个分组上停留后自动切换。移开、拖动、打开菜单或进入搜索时不会切组。

## 搜索前缀

普通输入只筛选本地条目。在 **设置 → 搜索** 选择默认网页引擎，输入前缀和关键词，回车或点击结果才会交给浏览器。

| 输入示例 | 效果 |
| --- | --- |
| `: 电路设计` 或 `/ 电路设计` | 使用默认引擎（初始为百度） |
| `:b 电路设计` 或 `baidu 电路设计` | 百度 |
| `:bing 电路设计` / `:g 电路设计` | 必应 / 谷歌 |
| `< "C:\Program Files\Demo\demo.exe" --help` | 运行指定文件，可带参数，路径建议加双引号 |
| `> echo hello` | 在 Windows 命令提示符中执行命令 |

**本地命令模式默认关闭**。最后两行和原有的 `cmd`、`setting` / `settings`、`shutdown`、`reboot`、`logoff`、`screenoff` 仅在勾选「启用搜索框命令模式」后生效。旧命令要求完整匹配。先显示预览，确认框默认选「否」；关闭操作提示不影响确认。不要执行来源不明的命令。

## 日常操作

- 条目编辑的目标、参数和起始位置各可输入 32,766 个 UTF-16 代码单元，名称和别名上限未变。输入框可容纳的长度不代表系统能执行同样长的命令，快捷方式解析、目录选择器和目标程序还可能有自己的限制。

- **设置 → 行为 → 显示操作提示**：默认开启。取消勾选后隐藏普通提示，不影响确认弹窗。保存失败、热键冲突等错误仍会显示，悬停可查看完整内容。
- **设置 → 行为 → 调整顺序前确认**：默认开启。拖动分组或条目、按名称或使用频率排序前先确认，默认选「否」。拖出列表松手或按 Esc 取消。若希望完全禁止排序，可勾选「锁定分组和条目顺序」。
- **右键 → 新建空白项**：右键项目会在它上方插入，右键列表空白处或分组则加到组尾。标题留空就是空白行；输入 `PCB绘制工具` 可自动加上两侧的 `----`，也可取消勾选或直接粘贴 `----PCB绘制工具----`。右键分隔行可再次编辑。分隔行不启动、不参与搜索，菜单排序只在各段内进行。
- 右键条目选择「固定到常用」或「取消固定」。点击放大镜，输入框留空时显示固定项目和最近成功启动的最多 10 个其他项目。禁用、回收站条目和分隔条不显示。主菜单「清空最近使用」不删除条目、固定状态或累计次数。
- **设置 → 行为**：可锁定排列顺序。**设置 → 窗口**：可分别锁定位置和大小（含分组栏宽度），主菜单可一键全锁或解锁。图标可选 16、20、24、32 逻辑像素，列表可选紧凑、标准或宽松。
- 窗口有一像素细边，外阴影由系统绘制。细滚动条悬停时加宽，细线两侧也可以按住拖动。
- 聚焦主窗直接打字，支持名称、别名、常用汉字拼音首字母（如计算器 `jsq`）、英文缩写和模糊匹配；同等匹配按启动次数排序，不改手工排列。按上下键选中，回车启动，Esc 退出搜索。
- Tab 切换下一组，Ctrl+Tab 返回上一组；双击分组栏空白新建，双击组名改名。编辑项目时在名称下方填写别名。
- 设置里可以控制托盘图标和唤出时跟随鼠标所在屏幕。托盘菜单可显示主窗、暂停已开启的自动隐藏、打开设置或退出。没有托盘也没有可用热键时，Esc 最小化而不隐藏。

## 目录结构

- `src/core/` — 纯 CRUD 核心：数据模型、JSON 持久化、备份轮转、journal、软删除/撤销。零 UI 依赖，可独立测试。
- `src/ui/` — DuiLib 界面层：窗口、列表控制器、搜索、对话框、图标、shell 服务实现。
- `tests/*.cpp` — 核心测试（不链接 DuiLib/shell32，注入 fake 执行器）。
- `docs/` — 开发计划、功能清单、VB6 UI 参考截图。

## 构建

在较新的 Windows 上使用 MSVC（本地验证为 VS 2022，含 ATL、Windows SDK）和 xmake。以下以 PowerShell 为例。DuiLib 是独立仓库，不是 mlaunch 的子模块。默认构建和 CI 通过 luiox-repo 的包定义拉取 `xmake.lua` 锁定的 DuiLib 提交 `4014be0`，包含 Win32 DPI、滚动布局、细滑块拖动和原生输入框修复。

```powershell
git submodule update --init -- third_party/libca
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
- 顶栏与弹窗按钮按当前 DPI 直接绘制，不再依赖磁盘 SVG 缓存。
- gtest — 测试框架

## 架构说明

`core` 与 `ui` 通过两个接口解耦：

- `core::LaunchExecutor` — 进程启动（UI 侧实现为 `ShellExecuteExW`，测试注入 fake）
- `core::ShortcutResolver` — `.lnk` 解析（UI 侧实现为 `IShellLinkW`，测试注入 fake）

数据文件：`launcher.v2.json`（数据）、`nassistant.settings.json`（设置）、
`backups/`（滚动备份 5 份 + 每日快照 30 份）、`operations.log`（操作 journal）。
