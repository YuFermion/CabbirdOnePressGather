# Cabbird One-Press Gather（一键统一采集）

面向 [Cabbird](https://github.com/CabbirdAP/Cabbird) 框架的独立第三方插件（纯公开 SDK，无硬编码偏移 / 无需单独维护 Profile），将直接采集物与镐/斧多下敲击类采集物统一为**按一下采集键（默认 `F`，支持疾跑 `Shift+F`）即可完成采集**：

- **直接采集物与掉落物**：`SimpleCollectionAction`、`Item`、`KiboEgg`、`Wumi` 及附近散落掉落物（`ItemEntity`），支持在自定义距离（1–40 米）内单次或批量范围采集。
- **工具采集物（镐子采矿 / 斧子伐木）**：`HitCollectionAction` 与 `toolTypeID == 1 / 2` 的矿石、树木节点，自动校验背包内是否有对应工具（`CollectionToolStore`）：
  - 拦截原版 `WorldInteractManager.TryTriggerButtonClick` 跳过三下敲击动画硬直（按一下即可自由移动）。
  - 通过原生 `BreakableItem.SetDamageRecord(..., InteractCollectTool)` 携带最优采集工具（`toolTypeId`、`toolCfgId` 与 `TDCollectionTool.damage`）按 ~300ms 间隔自动补满每一次伤害阶段直至采集完成，完整保留工具效率加成（斧/镐 `↑` 加成掉落）。
- **经过自动采集（可选开关）**：在设置面板开启“经过时自动采集 (无需按采集键)”后，走近或疾跑经过范围内的采集物与掉落物即可自动采集（约 200ms 节流，支持搭配“范围内全部目标”与距离滑块，不触碰 NPC / 宝箱 / 传送点）。

## 第三方插件源安装

在 Cabbird 的 **插件 → 第三方插件 → 添加插件源** 中添加：

```text
https://github.com/YuFermion/CabbirdOnePressGather/releases/latest/download/pluginmaster.json
```

然后在 **可用** 标签页中搜索 **One-Press Gather**（一键统一采集）安装并启用即可。

## 防误触与兼容性设计

- **非采集提示自动避让**：仅当近身（≤ 4.5 米）存在比采集物更近的真实 NPC / 宝箱 / 传送点等非采集交互提示时自动避让，过滤远距离 AOI 提示（如 `ChestTipsAction`、`FoundVoiceOnce`），不影响远距离与范围采集。
- **原生热键监听与冲突遵守**：通过 `cabbird.input` 的 `register_hotkey` 注册触发热键（并自动兼容疾跑时的 `Shift` 修饰键），不丢快按事件；若与其他插件热键冲突会在界面提示改键而不绕过冲突检查。
- **界面与剧情保护**：加载中、剧情播放中、游戏 UI 拦截战斗操作或宿主菜单捕获键盘时自动静默。
- **无硬编码偏移**：全部类型、方法、字段和枚举均在运行时通过 `cabbird.unity.il2cpp` v2 元数据校验解析；`TryTriggerButtonClick` Hook 使用可选的 `cabbird.unity.method-hook`，即使未来版本签名变化也会自动平滑降级到热键触发路径。

## 本地构建

需要 Windows x64、Visual Studio 2022（C++ 桌面开发工具链）、CMake 3.22+、PowerShell 7 与 GitHub CLI（`gh`）：

```powershell
New-Item -ItemType Directory -Force .temp/dependencies | Out-Null
gh release download v1.5.0 --repo CabbirdAP/Cabbird `
  --pattern Cabbird-1.5.0-sdk.zip --pattern Cabbird-1.5.0-tools.zip --dir .temp/dependencies
Expand-Archive .temp/dependencies/Cabbird-1.5.0-sdk.zip .temp/dependencies/sdk
Expand-Archive .temp/dependencies/Cabbird-1.5.0-tools.zip .temp/dependencies/tools

cmake --preset windows-vs2022 "-DCabbirdSDK_DIR=$PWD/.temp/dependencies/sdk/lib/cmake/CabbirdSDK"
cmake --build --preset windows-relwithdebinfo --target OnePressGather
./tools/package.ps1 -Repository YuFermion/CabbirdOnePressGather
```
