# 数据、设置与备份

同一 Windows 用户的多个安装目录共用 `%LOCALAPPDATA%\nassistant`。更改文件前先退出并备份整个目录。示例只展示部分字段；迁移步骤见[使用指南](usage.md)。

## 1. launcher.v2.json

位置：`%LOCALAPPDATA%/nassistant/launcher.v2.json`

```json
{
  "version": 2,
  "groups": [
    {
      "id": "group_xxx",
      "name": "Common",
      "order": 0,
      "items": [
        {
          "id": "item_xxx",
          "itemType": "app",
          "name": "Notepad",
          "targetPath": "C:\\Windows\\notepad.exe",
          "iconLocation": "C:\\Windows\\notepad.exe,0",
          "arguments": "",
          "launchCount": 0,
          "enabled": true
        }
      ]
    }
  ]
}
```

字段说明：

- `version`：数据版本，当前支持 `2`。
- `groups[].order`：分组显示顺序。
- `items[].itemType`：`app` 或 `separator`。
- `alias` 用于搜索，`pinned` 表示固定常用，`lastUsedMs` 与 `launchCount` 分别记录最近使用时间和累计启动次数。
- `targetPath`、`iconLocation`、`workingDir` 对应目标、图标、工作目录；`arguments` 单独保存，不参与批量路径改写。

### 兼容与恢复策略

- 仅在主文件不存在时首次迁移。读取失败会停止启动；空文件、不兼容版本、无可用组或损坏的结构会先另存为 `launcher.v2.json.bad.<timestamp>.bak`，再原子写入默认数据。备份或写入失败则保留原文件。
- 导入、启动和恢复共用 v2 校验：分组 ID 不重复，条目 ID 在整个数据集内不重复，分组需有 `items` 数组。空白分隔项允许名称为空。旧版 Poner 数据只通过首次迁移或导入读取。
- 覆盖主文件前，`backups/` 保存旧内容。`launcher.v2.YYYYMMDD.json` 只保留当天首次保存前的状态。滚动快照名为 `launcher.v2.YYYYMMDD-HHMMSS.json`，同秒后续快照加 `_000001` 等序号。默认保留最近 5 份滚动快照和 30 份每日快照。
- 备份失败会阻止覆盖。恢复时先校验所选文件，再备份当前数据；恢复失败保留当前数据和撤销记录。

## 2. nassistant.settings.json

位置：`%LOCALAPPDATA%/nassistant/nassistant.settings.json`

缺失的设置项采用默认值。已有设置文件无法读取、为空或不是有效 JSON 对象时，启动器提示错误并停止启动，不以默认值同步开机自启。

```json
{
  "hotkey": "Alt+1",
  "singleInstance": true,
  "executeHide": true,
  "executeToTray": false,
  "showRecycleBin": true,
  "currentGroup": "group_xxx",
  "groupPanelWidth": 220.0,
  "mainWindowWidth": 1040.0,
  "mainWindowHeight": 700.0
}
```

- `singleInstance`：同一 Windows 账户是否只运行一个启动器。默认 `true`，仅布尔值 `false` 允许多开。多个窗口共用数据与设置，保存前会检查磁盘内容，拒绝覆盖其他窗口已保存的改动。
- `hotkey`：全局热键，默认 `Alt+1`，空字符串不注册。修改热键失败时保留原热键。
- `executeHide`：启动成功后是否收起主窗口，默认开启。关闭时忽略 `executeToTray`；开启时 `executeToTray` 为 `false`（默认）表示最小化到任务栏，为 `true` 表示收至托盘。
- `showRecycleBin`：在分组栏显示已创建的回收站，默认开启。仅控制入口，不修改数据中 `recycle_bin` 组的 `hidden` 标志。
- `doubleClickLaunch`：是否需要双击启动。
- `doubleClickRenameGroup`：双击分组名进入编辑，默认关闭。旧配置没有此项时同样关闭，右键重命名不受影响。
- `closeMinimize`：默认关闭，点 × 或按 `Alt+F4` 直接退出。开启后收至托盘；两处菜单的「退出」仍结束进程。`trayIcon` 控制是否常驻托盘，不影响关闭时按需创建图标。
- `autoHide`：失去焦点时隐藏，默认关闭。切到桌面或资源管理器选文件时保留主窗，与 `executeHide` 分开设置。
- `currentGroup`：正常退出时记住的普通分组 ID；兼容旧设置中的分组名称。
- `showNotifications` 和 `confirmReorder`：普通提示与重排确认，默认开启。`commandMode` 和 `autoRelativePaths` 默认关闭。
- `groupPanelWidth`、`mainWindowWidth`、`mainWindowHeight`：初始分栏宽度和窗口尺寸，已有布局时优先恢复布局。

完整读写逻辑见 [launcher_core_persistence.cpp](../src/core/launcher_core_persistence.cpp)。

## 3. ui_state.ini

`[layout]` 下的 `splitter_width` 保存分组栏宽度。`[window]` 保存窗口正常尺寸 `width/height`、最大化标志 `maximized`、显示器原点 `monitor_x/monitor_y` 和相对工作区偏移 `offset_x/offset_y`。尺寸和偏移以 96 DPI 逻辑单位记录，兼容旧的 `left/top/right/bottom`。

布局变更后延迟保存，退出时再次保存。这里用 Windows INI 接口逐项写入，不是数据 JSON 的原子替换流程。详见 [app_window_lifecycle.cpp](../src/ui/app_window_lifecycle.cpp) 和 [app_window_internal.h](../src/ui/app_window_internal.h)。
