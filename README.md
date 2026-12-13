# Cabbird One-Press Gather（一键统一采集）

面向 [Cabbird](https://github.com/CabbirdAP/Cabbird) 框架的独立第三方插件（纯公开 SDK，无硬编码偏移 / 无需单独维护 Profile），将直接采集物与镐/斧多下敲击类采集物统一为**按一下采集键（默认 `F`）即可完成采集**：

- **直接采集物与掉落物**：`SimpleCollectionAction`、`Item`、`KiboEgg`、`Wumi` 及附近散落掉落物（`ItemEntity`）。
- **工具采集物（镐子采矿 / 斧子伐木）**：`HitCollectionAction` 与 `toolTypeID == 1 / 2` 的矿石、树木节点，自动校验背包内是否有对应工具（`CollectionToolStore`），支持：
  - **即时协议完成**（默认）：拦截原版 `WorldInteractManager.TryTriggerButtonClick` 避免进入敲击动画硬直，通过原生 `CSWorldMapObjInteract` + `MapService.TryInteractObject` 一步完成。
  - **原生自动连敲模式**：关闭即时协议后，按一下采集键即由插件按 ~300ms 间隔自动调用 `BreakableItem.OnDamageToDestroy` 补满剩余敲击次数直至采集完成。

## 第三方插件源安装

在 Cabbird 的 **插件 → 第三方插件 → 添加插件源** 中添加：

```text
https://github.com/YuFermion/CabbirdOnePressGather/releases/latest/download/pluginmaster.json
```

然后在 **可用** 标签页中搜索 **One-Press Gather**（一键统一采集）安装并启用即可。

## 防误触与兼容性设计

- **非采集提示自动避让**：当屏幕正处于 NPC 对话、宝箱、传送点等非采集 `[F]` 提示状态时默认自动避让，不抢占普通交互。
- **界面与剧情保护**：加载中、剧情播放中、游戏 UI 拦截战斗操作或宿主菜单捕获键盘时自动静默。
- **无硬编码偏移**：全部类型、方法、字段和枚举均在运行时通过 `cabbird.unity.il2cpp` v2 元数据校验解析；`TryTriggerButtonClick` Hook 使用可选的 `cabbird.unity.method-hook`，即使未来版本签名变化也会自动平滑降级到按键监听路径。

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
