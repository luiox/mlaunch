# 数据格式说明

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
- `items[].launchCount`：启动次数统计。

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
  "executeHide": true,
  "currentGroup": "group_xxx",
  "groupPanelWidth": 220.0,
  "mainWindowWidth": 1040.0,
  "mainWindowHeight": 700.0
}
```

字段说明：

- `hotkey`：快捷键字符串（保留字段）。
- `executeHide`：执行后是否隐藏主窗口。
- `currentGroup`：当前分组 ID（可为空）。
- `groupPanelWidth`：左侧分栏宽度。
- `mainWindowWidth/mainWindowHeight`：主窗口尺寸。

## 3. ui_state.ini

位置：`%LOCALAPPDATA%/nassistant/ui_state.ini`

- `layout.splitter_width`：分栏宽度。
- `window.left/top/right/bottom`：窗口矩形。
- `window.width/height`：窗口尺寸。
- `window.maximized`：是否最大化。

写入策略：

- 通过防抖定时器延迟写入。
- 先写临时文件后原子替换，避免中断造成半写入文件。