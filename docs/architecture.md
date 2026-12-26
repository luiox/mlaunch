# mlaunch 架构

[构建与测试](../CONTRIBUTING.md) · [数据格式](data_format.md) · [界面回归](ui_flow.md) · [发布](RELEASING.md)

## 从哪里开始读

| 要修改的行为 | 入口与边界 |
| --- | --- |
| 启动、单实例和窗口初始化 | [main.cpp](../src/ui/main.cpp) 先记录启动工作目录，再初始化 DuiLib。用[账户互斥体](../src/core/user_mutex.h)和旧版会话标记判断重复启动；只读探测开关后异步唤醒原窗口或允许多开。只有获准启动的进程才执行 `LoadBackendData()`，成功后再创建窗口。 |
| 分组与项目增删改、撤销 | [core::LauncherBackend](../src/core/launcher_core.h) 管理数据；[launcher_core.cpp](../src/core/launcher_core.cpp) 处理变更和失败回滚。保存失败时不能留下看似成功的内存状态或日志。 |
| 读取、备份与导入 | [持久化](../src/core/launcher_core_persistence.cpp) 处理首次加载、备份与恢复；[导入](../src/core/launcher_import.cpp) 负责格式校验、预览和合并；[路径转换](../src/core/portable_path.h) 处理便携路径。 |
| 项目启动 | [启动逻辑](../src/core/launcher_core_launch.cpp) 通过 `LaunchExecutor` 调用 [Shell 实现](../src/ui/shell_services.cpp)。快捷方式由 `ShortcutResolver` 解析。测试注入替身，不运行真实程序。启动成功但统计保存失败时，只报告保存错误，不重试启动。 |
| 搜索和列表 | [SearchController](../src/ui/search_controller.cpp) 解析输入并调用 [LauncherSearch](../src/core/launcher_search.cpp)；[ListController](../src/ui/list_controller.cpp) 负责渲染。仅连续文本筛选复用行，快速访问、命令预览、编辑和外观变化都会重建。 |
| 窗口、菜单和弹窗 | [AppWindow](../src/ui/app_window.cpp) 协调 [交互](../src/ui/app_window_interaction.cpp)、[菜单](../src/ui/app_window_menus.cpp) 和 [生命周期](../src/ui/app_window_lifecycle.cpp)。[DialogManager](../src/ui/dialog_manager.cpp) 管理分组、条目和设置窗口。 |

## DuiLib 交互注意事项

- 主窗通过 `Notify` 接收控件通知，通过 `HandleCustomMessage` 处理窗口消息。原生 EDIT 持焦时，键盘消息发给子窗口。需要在消息分发前处理的 Esc、方向键等走 `TranslateAccelerator`，只吞掉已处理的消息。
- 搜索框从隐藏切到可见时，先完成布局再给焦点。`GetNativeEditWindow()` 返回的句柄只在当前操作中借用，失焦或关闭后不要缓存。
- 分组和项目用 ID 关联，不能拿筛选前的行号当作新选择。`SelectItem` 会尝试把行滚到可见区域；新行尚未布局时，先记住目标位置，再由 [ItemListUI](../src/ui/ui_controls.cpp) 在滚动范围确定后恢复。
- 顶栏与弹窗按钮按 DPI 绘制。[文件图标](../src/ui/file_icon_control.cpp) 交由后台线程请求，界面线程通过定时器刷新待完成的控件。更新路径或销毁控件时须取消旧请求的界面订阅。不要让窗口关闭等待可能阻塞的 Shell 扩展。
- [布局计算](../src/ui/window_layout.h) 与 [DPI 处理](../src/ui/dpi_helper.cpp) 分开。修改尺寸前先区分逻辑单位和物理像素；模拟缩放不能代替真实多屏和输入法验证。

## 仓库边界

构建目标、源文件和 DuiLib 锁定版本见 [xmake.lua](../xmake.lua)。`mlaunch-core` 不依赖 DuiLib；`mlaunch` 包含 Windows UI、Shell 和 [版本与对话框资源](../src/ui/preview.rc)；`core_tests` 默认用于现代构建，XP x86 可用 `tools/build_xp.ps1 -WithTests` 单独构建测试程序。框架修改在独立的 [DuiLib 仓库](https://github.com/luiox/DuiLib_DuiEditor) 提交。
