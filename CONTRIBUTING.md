# 参与 mlaunch

欢迎报告问题、补充文档和提交代码。使用中文或英文均可。先搜索 [Issues](https://github.com/luiox/mlaunch/issues) 与已有 PR，涉及数据格式、交互流程、依赖替换或大范围重构时，请先开 Issue 讨论方案。

## 本地开发

在 Windows 上安装 Git、xmake 和包含 C++ 桌面开发、ATL、Windows SDK 的 Visual Studio 2022。Fork 后克隆自己的仓库，在项目根目录用 PowerShell 执行：

```powershell
git submodule update --init -- third_party/libca
git switch -c fix/short-description
xmake f -y -p windows -a x64 -m release --runtimes=MD --winxp=n --duilib_src=
xmake build -y mlaunch
xmake build -y core_tests
xmake run core_tests
```

将 `release` 改成 `debug` 可检查另一种配置。默认拉取锁定的 DuiLib。若指定本地 `--duilib_src` 调试，提交前切回默认依赖再测；框架修改请在对应仓库单独提交，并在本仓注明所需提交号。

DuiLib 不是本仓子模块。联调可将配置命令中的 `--duilib_src=` 替换为 `--duilib_src=../DuiLib_DuiEditor`。只需初始化 `third_party/libca`。x64 Release 产物位于 `build/windows/x64/release/`。

- 修改前先看[架构与 DuiLib 注意事项](docs/architecture.md)，涉及持久化时核对[数据格式](docs/data_format.md)。
- 界面回归按[交互检查步骤](docs/ui_flow.md)执行。可用 `tools/shot.ps1` 辅助截图；回退到屏幕拷贝时可能截到其他窗口，分享前先检查内容。
- 待处理的问题和改进建议统一放到 [Issues](https://github.com/luiox/mlaunch/issues)，已发布改动见[更新日志](CHANGELOG.md)，不另行维护开发会话记录或多份功能清单。

## 实验性 x86 构建

```powershell
.\tools\build_xp.ps1
# 可选：在开发机上使用真实 XP 32 位系统 DLL 副本核对导入表
python tools/check_xp_pe.py --system-dir D:\XP-SP3\System32 build/windows/x86/release/mlaunch.exe
```

脚本优先使用同级 DuiLib 源码，可用 `-DuiLibSource` 覆盖；没有同级目录时使用上述锁定包。它从 NuGet 下载并校验 YY-Thunks 1.2.3（也可传入 `-ThunksPackage` 指定本地包），将 XP 兼容对象链接到 x86 Release `/MT`，Windows 子系统版本设为 5.01。输出 `build/windows/x86/release/mlaunch.exe`。默认不下载 GoogleTest。恢复现代构建时重新执行上面的 x64 配置命令。

要在目标机上回归核心逻辑，改用 `./tools/build_xp.ps1 -WithTests`，将同目录的 `core_tests.exe` 单独复制到 XP 测试目录，运行 `core_tests.exe --gtest_output=xml:xp-results.xml`。该程序使用临时目录和模拟启动器，不操作真实启动项。可同时传 `-XpSystemDir` 检查两个程序的导入表；GDI+ 和公共控件应使用目标机 WinSxS 中匹配的 32 位 DLL 副本。不要往系统目录复制 DLL。

CI 单独构建实验性 XP x86 版，在现代 Windows 上运行 x86 核心测试，并执行 `python tools/check_xp_pe.py --build-only build/windows/x86/release/mlaunch.exe`，仅检查 x86 GUI、子系统 5.01、允许的直接依赖和部分已知不兼容 API。通过不代表 XP 可启动。CI 附件仅供测试，不替代 x64 正式包。

完整静态检查不传 `--build-only`。检查脚本需 Python 3.8+。退出码 0 表示未发现静态阻断项，1 表示有阻断项，2 表示证据不完整（例如缺少 XP DLL）。可重复使用 `--dep-dir` 补充其他依赖目录。静态结果不证明系统兼容；发布前需在真实目标系统或虚拟机上验证启动、中文输入、快捷键、Shell 图标与启动条目。旧 CPU 应具备 SSE2。

XP SP3 x86 回归：在独立测试账户下把程序复制到可写目录，不要带入真实配置。确认首次启动和重开、中文搜索和编辑、拖入 `.exe` / `.lnk`、启动记事本、收至托盘后点击恢复、托盘菜单退出、全局快捷键和文件夹选择。记录系统版本、缩放、构建提交与完整报错；不能启动时先区分缺 DLL、缺入口点和启动后崩溃。

## 提交与验收

1. 一个 PR 解决一个问题，从最新 `main` 建分支，目标通常为 `main`。小步提交，例如 `fix(ui): 保留切换页面时的编辑内容`。不要把格式化、依赖升级和功能重写混在一起。
2. 核心逻辑放在 `src/core`，窗口与 Shell 操作放在 `src/ui`。用 `tests/` 的假执行器测试启动行为。修复缺陷时，尽可能先写能复现问题的测试。配置变更要兼容缺失字段并检查保存、重启和取消。
3. UI 改动请附 100% 和 200% 的对比或说明未测环境，检查小窗口、键盘焦点及滚动。标明截图方式、实际显示器或模拟 DPI。测试时使用隔离账户或虚拟机和虚构数据；不要切换真实自启、运行个人命令或覆盖原版文件。
4. 运行 `git diff --check`，只提交相关文件。不要上传个人配置、操作日志、真实路径、凭据或未打码截图。提交 PR 时说明关联 Issue、验证结果和限制；主线合入前检查 Debug / Release 两项 CI。
5. 面向用户的改动写入 [CHANGELOG.md](CHANGELOG.md) 的「未发布」部分。代码按本项目 [MIT 许可](LICENSE) 提交，新增依赖需说明来源并更新第三方声明。

项目外部工具自身的问题请提交给相应项目。如果影响 mlaunch，请在本仓提供不依赖该工具的复现方法。发布流程见[维护者指南](docs/RELEASING.md)。
