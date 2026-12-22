# HK: Dual Souls — 汉化双屏增强版 v1.2.4

> 完整汉化 · 双屏下屏显示与画面自由调节 · 触控与 UI 排版深度优化

基于 [`igawa6/dualsouls`](https://github.com/igawa6/dualsouls) v1.0.3 的非官方中文汉化与双屏体验增强补丁（ARM64）。保留原版双屏玩法、按键/触控逻辑及存档兼容性。

> **性质**：非官方爱好者补丁，与 Team Cherry、上游作者无从属或认可关系；需合法拥有《空洞骑士》游戏本体。本版已正式发布为 [GitHub Release v1.2.4](https://github.com/willow02/dualsouls-cn-dualscreen/releases/tag/v1.2.4)；上一版本为 v1.2.3。

## 最终定向修订：只同步输入，不再用输出触发循环

首轮 v1.2.4（本地 `05ec11f`）修正了克隆件的 `LevelReady` 清除问题，但随后审查发现两条边界：`GameMap.pd` 可能在 Mod 读档后仍指向旧 `PlayerData`；把已算出的 `currentScenePos` 当作输入逐帧比较、再写回 `(0,0,0)`，会在副本自己完成定位后持续触发同步。最终包已做以下定向收敛：

- `clone.gm / pd / hero` 每次都从实时 `GameManager.instance / PlayerData.instance / HeroController.instance.gameObject` 获取，**不再从 `realMapGm` 复制**，也不依赖它缓存的对象。
- 状态比对只覆盖 **11 个输入几何/房间值**（原点偏移、宽高、`inRoom`、门坐标、门原点、门宽高）及门场景/区域引用、场景变化、实时引用变化、`bad_clone_scene`。`currentScenePos` 不再比较或覆盖；只有克隆的 `currentScene` 为空或不属于 `mapClone` 的组件树时才要求重新定位。
- `hk_map_room_sync_action` 处理 `refs_changed` / `scene_changed` 时不再推迟到下一帧；`PositionCompass(false)` 与状态同步在同一帧一次完成。稳态的房间输入没有变化，动作值为 0，**不会按 60 Hz 遍历地图树**；瞬态缺 `Transform` 时保留下一帧重试，不会吞掉唯一的跳变。
- 修复调用了错误的 `GameMap` 地址：`HKDualScreen.mapClone` 是 `GameObject` 根，只用于边界/渲染器扫描；地图房间镜像与定位使用 `HKDualScreen.mapGm` 这个 `GameMap` 组件。此前将根当作组件读写正是 `refs=1` 不收敛及特定堆布局下 `PositionCompass` 访问野指针引发 `SIGSEGV` 闪退的直接原因。
- 稳定性加固：将 `GameMap.LevelReady` 挂钩修正为保留 IL2CPP ARM64 二参 `(self, MethodInfo*)` ABI；通过运行时反射解析 `UnityEngine.Object.m_CachedPtr`，在跨场景与切档期间对 Unity 对象做存活保护并复用 `transform_is_within`；`PositionCompass` 若抛出托管异常或暂未定位则自动下一帧重试。
- 反射、`LevelReady` 克隆保护、动态手动 tilemap 偏移和原生地图布局逻辑均保持通用，不含场景名或护符 ID 硬编码；正式源码及库无 `diag2` / `map_log_state` 临时诊断。

主机回归：逻辑 **179 passed, 0 failed**，存档恢复 **20 passed, 0 failed**。

### 本最终包的文件校验

- APK：`HK-Dual-Souls-CN-DualScreen-v1.2.4.apk`，37,248,228 字节，SHA-256 `9a339e2bcc99e31095a225c179c05f8413ccb99df28fad4b9d12aedb6f49a989`。
- 包内 `libhkrpduo.so`：3,049,056 字节，SHA-256 `a6dbd1b9b4eaec265a1cef7ec6416a6b1d6e5d5cbe4a9b8ebbd5713de7659403`；其它库、DEX 与首轮一致，签名证书不变。
- `zipalign -c -p 4` 退出 0；`apksigner` v2/v3 通过；真机 `93c78bba` 覆盖安装并完成格 1/格 2/格 3 连续无崩溃及稳态 0 刷屏实测（详情见 `验证记录_v1.2.4.md` 第 7 节）。本版已正式发布：[GitHub Release v1.2.4](https://github.com/willow02/dualsouls-cn-dualscreen/releases/tag/v1.2.4)。

以下为首轮 v1.2.4 的根因取证与实现说明；其中提及“14 项比较/从 realMapGm 复制引用”的历史实现已在上面最终修订中替换。

## v1.2.4：副屏指南针按原生房间状态定位

### 真机现象与根因

在 Mod 菜单存档格 1（`Cliffs_02`，呼啸悬崖），主屏角色站在右侧最高处的双头灯柱旁，旧版副屏地图的指南针却显示在下方约三分之一、靠「德特茅斯」的位置。此前 `diag2` 在同机同场景取得：

| 对象 | `originOffset` | `sceneSize` | 结果 |
| --- | --- | --- | --- |
| 实时原生 `GameManager.instance.gameMap` | `(0.00, 82.00)` | `(240.00, 160.00)` | `(heroY 28.41 + 82) / 160 = 0.690`，落在右上台地 |
| 辅屏克隆 `mapGm`（被重置） | `(0.00, 0.00)` | `(240.00, 85.00)` | `(28.41 + 0) / 85 = 0.334`，掉到下方三分之一 |

`GameMap.GetTilemapDimensions()` 位于 `LevelReady()` 内部，每次都会清零 `originOffsetX/Y` 并读取原始 tilemap 宽高。场景对呼啸悬崖等特殊房间调用 `SetManualTilemap(0, 82, 240, 160)`、`SetCustomCompassPos(...)`、`SetDoorValues(...)`、`SetInRoom(...)`，修改的是**原生** `GameMap`。上游 `HKDualScreen.Bottom.Map.cs` 在 `MirrorRoomState(m)` 后立刻调用 `m.LevelReady()`；旧补丁的 `map_sync_compass()` 又错误地重复了这一调用，把刚镜像的偏移/尺寸抹回默认值，于是克隆指南针按错误的 85 像素高度定位。问题与场景名无关，凡是依赖手动 tilemap、室内偏移或特设指南针坐标的房间都可能受影响。

### 通用修复

1. **运行时反射取得实时单例**：`il2cpp_reflect` 动态解析 `GameManager.gameMap` 及 `GameMap.originOffsetX/Y`、`sceneWidth`、`sceneHeight`、`inRoom`、门坐标/场景/区域/原点/尺寸、`currentScenePos`、`currentScene`、`compassIcon`、`displayingCompass` 等字段；不依赖克隆缓存，不写死字段偏移或场景名。
2. **保护克隆的 `GameMap.LevelReady()`**：在 `0x1C6481C` 的原生 `LevelReady` 上仅拦截 `this != realMapGm` 且原生尺寸已有效的调用。克隆件不再清零，改为从实时原生图完整同步；**原生 `realMapGm` 永远直接执行原函数**。方法/类由首次地图回调惰性解析，在已加载的 Gum 托管线程内安装。
3. **每个地图帧镜像并定位**：读取实时 `GameManager.gameMap`、`PlayerData` 与角色引用；只要原点偏移、尺寸、室内状态、门或场景变化，或引用/场景对象更换、副本尺寸/场景可疑，就把原生状态完整写入副本。场景名仅在原生值非空时复制；门引用整套替换（包括原生命名为空时清掉旧门）。仅当原生值有效且场景已落定时调用 `PositionCompass(false)`；受保护的 `LevelReady` 同步路径则要求立即完成副本初始化。原生也无有效尺寸时才允许对副本回退原 `LevelReady`；不会用原生件当克隆件。
4. **同房间动态修改与切页**：每帧持续检查 `SetCustomCompassPos` / `SetManualTilemap` 后的字段变化并重新定位；从物品栏等切回地图页时，引用与状态复核后指南针保持同一位置。
5. **正式版清理**：移除 `map compass diag2`、`map_log_state` 等试验输出与状态，保留有限、带标记的正常运行日志。

纯规则位于 `native/portable/hk_logic.c/.h`（房间值有效性、是否需同步、回退决策），平台侧只负责反射、读写和托管调用。新增测试覆盖普通房、手动偏移房、室内房、空/零尺寸、未落定、回退与字段有效性等边界。

### v1.2.4 代码审查与优化清单

- 删除 `map_fit.c` 的 `diag2` 取证代码及 `map_log_state` 临时全局；正式源码无 `diag2`/`map_log_state` 引用。
- `LevelReady` 保护在首次地图路径解析并安装，修正保护分支与实时分支的 `PositionCompass(false)` 调用方式；最终 93c78bba 回归两路径均 `err=0`。
- 克隆同步集中到单一路径，简化跨帧临时 pointer 特判；不再把地图副本当作原生件调用会破坏状态的 API。
- `map_collect_rects` 缓存 `GetComponentsInChildren` 的 `MethodInfo` 和已验证的 `Renderer` 类型，降低每帧托管查找；仍对空返回值、非 Renderer 项及托管异常安全退出。
- 反射层新增地图字段走动态偏移/类型校验，缺项时安全禁用新逻辑；原有字段仍按需解析。镜像门相关字段时清空旧引用，避免把上一房间的门或场景串到新房间。
- 逐项检查 `map_fit.c`、`map_pan.c`、`equipped_charms.c`、`charm_item_fix.c`、`dialogue_fix.c`、`hud_tutorial_fix.c`、`menu_touch.c`、`il2cpp_reflect.c`、`hkrpduo.c`、`portable/hk_logic.c` 的分配/归还在同路径配对、静态缓存生命周期、异常返回及版本注释。未发现新引入的跨读档业务缓存泄漏；保留的 host 类型/方法缓存为进程级只读引用，临时 UTF-8 转换仍由责任路径释放。
- `hkrpduo` 版本与日志统一为 `v1.2.4`；新增纯逻辑测试并入 `tests/test_hk_logic.mjs`。

## 最终产物（v1.2.4）

- 首轮（已被上面的定向修订最终包替换）：APK 37,248,228 字节，SHA-256 `d6b226bd05360418c31507080d7139b25021a9c74b38b04c53ab7f79ffd3508e`；`libhkrpduo.so` 3,047,840 字节，SHA-256 `e6730830c41ab429dc60a5735f5bd101c212a1005a7bef622ad0c2782443a302`。
- 包内 `classes.dex`（197,960 字节）、`libhkgpu.so`（17,152 字节）与 `libil2cpp.so` 均沿用 v1.2.3；未改游戏原始库或 DEX。APK 与上一版同签名（证书 SHA-256 `268c18cff9451df38e84ff3b708a62df0c607b0fbb8e6c8006d081c6f781dacd`），可直接 `adb install -r` 覆盖。
- 校验：ZIP 41 项，`testzip=None`；`zipalign -c -p 4` 退出码 0；apksigner v2/v3 均 true；设备回拉 `base.apk` 的 SHA-256 与交付 APK 一致。
- 首轮测试：`tests/run_logic_tests.ps1` **175 passed, 0 failed**；存档恢复 **20 passed, 0 failed**。最终修订后的测试数与构建校验见上方；真机记录见 `验证记录_v1.2.4.md`。

## 从 v1.0.6-hotfix2 以来保留的核心增强

- **中文与字体**：启动器静态/动态文案与下屏 90 条 Mod 文本、分组、状态、详情和存档格操作全部中文化；CJK 字体回退与 TMP 字形兼容修复。
- **下屏画面设置**：启动器「下屏显示设置」居中并仿原按钮样式；画面比例自动/4:3/3:2/16:10/16:9、等比适应/铺满/拉伸、缩放与 x/y 偏移，触摸逆映射同步。启动器另有原仓库与本版仓库的可点击链接。
- **主屏护符同步**：v1.2.1 曾修复图标行刷新；v1.2.3 针对读 Mod 快照后原件缓存旧 `PlayerData`、原生 `BuildCharmList` 早于新值写入的问题，核对原件真实装备节点及视觉图标，必要时重绑实时 `PlayerData` 并退休旧图标克隆后受控重建。长椅与随处更换模式、装备/卸下及新获得护符均可更新主屏左上已装备行与凹槽，不按护符 ID/名称/进度写死。
- **副屏地图**：按当前区域重叠连通簇拟合（v1.2.3），修复安息之地离群页把相机拉远/错位；1× 支持单指拖动、动态世界/视口夹取并保留至少一半可见范围，RESET 平滑回正，切页回到初始适配（v1.2.0）。
- **文本布局与触控**：物品栏 `PRESS/HOLD/TAP` 依据 TMP 与按键图标真实边界居中；无提示物品的副屏护符名称/说明/费用圆点防重叠；原生主屏菜单不被副屏修图误改。对白排版、教程 HUD 黑屏修复、中文页签整列命中区、底屏齿轮稳定锚点与切页滑动相机修复均保留。
- **已知边界**：主要在 Retroid Pocket Duo Lite Plus / Android 16 / ARM64 与 1280×960 副屏验收；其他机型与所有画面比例组合未穷举。历史记录中的个别交互场景（非本轮地图/护符）不能视为穷尽全部存档进度。

## 安装与边界

- 仅本补丁旧版同签名 APK 可直接覆盖升级，数据与存档保留；从上游原版或不同签名版本切换需先备份存档并处理卸载。
- 仍需合法拥有游戏本体并自行导入数据；本仓库不含游戏 OBB/二进制/存档。
- 本次 v1.2.4 真机验证范围为存档格 1「呼啸悬崖」的指南针修复、切页保持、1× 拖动和 RESET，存档格 2「真菌荒地」与存档格 3「安息之地」的居中回归；本轮未继续深入新的 NPC 对话测试，也不宣称重跑所有历史功能组合。
