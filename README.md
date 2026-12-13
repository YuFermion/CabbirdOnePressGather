# Cabbird One-Press Gather（一键统一采集）

面向 [Cabbird](https://github.com/CabbirdAP/Cabbird) 框架的独立第三方插件（纯公开 SDK，无硬编码偏移 / 无需单独维护 Profile），将地图上的三类可采集物统一为**按一下采集键（默认 `F`）即可完成采集**：

1. **类型 1（按一下直接采集）**：`SimpleCollectionAction`、`Item`、`KiboEgg`、`Wumi` 及附近散落掉落物（`ItemEntity`）。
2. **类型 2（攻击一下采集）**：`BreakableItem` 中 `toolTypeID == 0` 的攻击破坏类采集物（无原版 `F` 提示时，靠近还会自动显示轻量屏幕提示）。
3. **类型 3（镐子 / 斧子敲三下采集）**：`HitCollectionAction` 与 `toolTypeID == 1 / 2` 的矿石、树木节点，自动校验背包内是否有对应工具（`CollectionToolStore`），支持：
   - **即时协议完成**（默认）：拦截原版 `WorldInteractManager.TryTriggerButtonClick` 避免进入敲击动画硬直，通过原生 `CSWorldMapObjInteract` + `MapService.TryInteractObject` 一步完成。
   - **原生自动连敲模式**：关闭即时协议后，按一下采集键即由插件按 ~300ms 间隔自动调用 `BreakableItem.OnDamageToDestroy` 补满剩余敲击次数直至采集完成。

## 防误触与兼容性设计

- **非采集提示自动避让**：当屏幕正处于 NPC 对话、宝箱、传送点等非采集 `[F]` 提示状态时默认自动避让，不抢占普通交互。
- **界面与剧情保护**：加载中、剧情播放中、游戏 UI 拦截战斗操作或宿主菜单捕获键盘时自动静默。
- **无硬编码偏移**：全部类型、方法、字段和枚举均在运行时通过 `cabbird.unity.il2cpp` v2 元数据校验解析；`TryTriggerButtonClick` Hook 使用可选的 `cabbird.unity.method-hook`，即使未来版本签名变化也会自动平滑降级到按键监听路径。

## 构建与打包

需要 Windows x64、Visual Studio 2022（C++ 桌面开发工具链）、CMake 3.22+、PowerShell 7 与 GitHub CLI（`gh`），或直接推送到 GitHub 触发 `.github/workflows/plugin.yml` 自动构建。

### 本地构建命令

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

构建产物 ZIP 位于 `dist/`；手动安装时解压到 Cabbird 运行包的 `Cabbird/plugins/OnePressGather/`，然后在宿主插件管理器中启用即可。
