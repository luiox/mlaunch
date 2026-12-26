# mlaunch

Windows 桌面启动器，使用 C++ 和 DuiLib 重写 Poner。可按分组整理程序、文件和文件夹，也可以直接输入名称、别名或拼音首字母搜索。

[下载 Windows x64 正式版 / XP x86 实验版](https://github.com/luiox/mlaunch/releases/latest) · [更新日志](CHANGELOG.md) · [使用指南](https://github.com/luiox/mlaunch/blob/main/docs/usage.md) · [反馈问题](https://github.com/luiox/mlaunch/issues/new/choose)

## 安装与升级

1. 在 GitHub Releases 的 **Assets** 中选择 `mlaunch-v版本号-windows-x64.zip`（正式版，需要 x64 Visual C++ 运行库）。Windows XP 32 位用户请选择单独的 `mlaunch-v版本号-xp-x86-experimental.zip`（实验版，静态运行库）。`.sha256` 是配套校验文件。
2. 如果已安装，从主菜单选择「退出」，备份 `%LOCALAPPDATA%\nassistant`。**同一 Windows 用户的不同安装目录共用这份配置**，升级不必重新导入。
3. 完整解压到固定目录，运行 `mlaunch.exe`。两个包均不含个人配置。

## 开始使用

| 想做什么 | 操作 |
| --- | --- |
| 添加项目 | 把文件拖入列表，或在项目区空白处右键选择「添加项目」 |
| 快速启动 | 默认热键 `Alt+1` 唤出，直接打字，按 ↑ / ↓ 选择，回车启动。`Esc` 退出搜索 |
| 切换分组 | 在主窗口按 `Tab` 到下一组，`Ctrl+Tab` 回上一组 |
| 整理长列表 | 右键「新建空白项」插入分隔标题，例如 `----PCB绘制工具----` |
| 找到常用项目 | 右键项目「固定到常用」，点放大镜并留空搜索框，查看固定和最近使用的项目 |
| 防止多开 | 「设置 → 启动 → 同一账户只运行一个启动器」默认开启，重复启动会唤出已有窗口 |
| 避免误操作 | 在「设置 → 行为」调整双击启动、双击分组重命名、重排确认和操作提示 |

## 从 Poner 迁移

先备份原文件。在「主菜单 → 导入数据」选择 Poner 的 `Data.json`，预览后选择合并或覆盖恢复。**覆盖会替换全部分组**，已有数据请先导出。原版专有 `.rdj` 格式尚未验证。

要随工具盘移动程序，可在「主菜单 → 路径转换」预览并生成 `%rp%` / `%cr%` 相对路径。路径转换不会搬移文件，也不会把本地配置变成便携配置。换电脑前请先导出数据。

## 项目文档

- [使用指南](https://github.com/luiox/mlaunch/blob/main/docs/usage.md)：导入规则、相对路径、搜索前缀和窗口设置。
- [数据与备份](https://github.com/luiox/mlaunch/blob/main/docs/data_format.md)：数据文件、备份和损坏恢复。
- [构建与贡献](https://github.com/luiox/mlaunch/blob/main/CONTRIBUTING.md) · [架构](https://github.com/luiox/mlaunch/blob/main/docs/architecture.md) · [交互回归](https://github.com/luiox/mlaunch/blob/main/docs/ui_flow.md) · [发布流程](https://github.com/luiox/mlaunch/blob/main/docs/RELEASING.md)

[MIT 许可](LICENSE) · [第三方声明](THIRD-PARTY-NOTICES.txt)
