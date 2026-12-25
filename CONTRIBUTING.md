# 参与 mlaunch

欢迎报告问题、补充文档和提交代码。使用中文或英文均可。先搜索 [Issues](https://github.com/luiox/mlaunch/issues) 与已有 PR，涉及数据格式、交互流程、依赖替换或大范围重构时，请先开 Issue 讨论方案。

## 本地开发

在 Windows 上安装 Git、xmake 和包含 C++ 桌面开发、ATL、Windows SDK 的 Visual Studio 2022。Fork 后克隆自己的仓库，在项目根目录用 PowerShell 执行：

```powershell
git submodule update --init -- third_party/libca
git switch -c fix/short-description
xmake f -y -p windows -a x64 -m release --winxp=n --duilib_src=
xmake build -y mlaunch
xmake build -y core_tests
xmake run core_tests
```

将 `release` 改成 `debug` 可检查另一种配置。默认拉取锁定的 DuiLib。若指定本地 `--duilib_src` 调试，提交前切回默认依赖再测；框架修改请在对应仓库单独提交，并在本仓注明所需提交号。

## 提交与验收

1. 一个 PR 解决一个问题，从最新 `main` 建分支，目标通常为 `main`。小步提交，例如 `fix(ui): 保留切换页面时的编辑内容`。不要把格式化、依赖升级和功能重写混在一起。
2. 核心逻辑放在 `src/core`，窗口与 Shell 操作放在 `src/ui`。用 `tests/` 的假执行器测试启动行为。修复缺陷时，尽可能先写能复现问题的测试。配置变更要兼容缺失字段并检查保存、重启和取消。
3. UI 改动请附 100% 和 200% 的对比或说明未测环境，检查小窗口、键盘焦点及滚动。标明截图方式、实际显示器或模拟 DPI。测试时使用隔离账户或虚拟机和虚构数据；不要切换真实自启、运行个人命令或覆盖原版文件。
4. 运行 `git diff --check`，只提交相关文件。不要上传个人配置、操作日志、真实路径、凭据或未打码截图。提交 PR 时说明关联 Issue、验证结果和限制；主线合入前检查 Debug / Release 两项 CI。
5. 面向用户的改动写入 [CHANGELOG.md](CHANGELOG.md) 的「未发布」部分。代码按本项目 [MIT 许可](LICENSE) 提交，新增依赖需说明来源并更新第三方声明。

项目外部工具自身的问题请提交给相应项目。如果影响 mlaunch，请在本仓提供不依赖该工具的复现方法。发布流程见[维护者指南](docs/RELEASING.md)。
