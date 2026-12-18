# HK: Dual Souls — 汉化双屏增强版

**发布版本：v1.0.6-hotfix2（正式发布）**

**副标题：完整汉化 · 双屏下屏显示与画面自由调节**

基于上游 `igawa6/dualsouls` v1.0.3 的 ARM64 APK 重打包，是非官方补丁，不是 Unity 编辑器重新导出的安装包。包名保持 `igawa6.dualsouls`，可直接覆盖更新。

> **请使用本 hotfix2 取代 v1.0.6 和 v1.0.6-hotfix。** hotfix2 修复了在 Mod 菜单直接读取第 2 个存档槽后与 NPC（科尼法）交谈时立即闪退的问题，已正式发布到 [GitHub Releases](https://github.com/willow02/dualsouls-cn-dualscreen/releases/tag/v1.0.6-hotfix2)。

## hotfix2：NPC 对话闪退

- **现场与精确位置**：从 Mod 菜单读取第 2 个存档槽后，存档恢复到 `Fungus1_06` 的科尼法处。靠近并按“聆听”后进程立即消失；现场 tombstone 的 native 调用栈落在 `libhkrpduo.so` 的 `stabilize_dialogue_frame`。v1.0.6 拆分 `dialogue_fix.c` 时，把 v1.0.5 正确的 `g_free(name)` 抄成了 libc `free(name)`。`diagnostic_object_name()` 经 `g_utf16_to_utf8()` 返回 GLib 分配的字符串，不能交给 libc 堆释放；第一次对白排版读取 Renderer 名称时堆校验中止。
- **修复**：`native/dialogue_fix.c` 使用匹配的 `g_free`。另外在 `dialogue_fix_on_center_leave` 中，调用前后都检查对白是否仍开启；关闭、姓名未路由或克隆缺失、相机或克隆变更时重置姓名门控和帧缓存，避免淡出回收后携带旧指针进入下一帧。
- **真机复测**：最终签名包覆盖安装后，冷启动、打开 Mod、滚到存档格 2 并读取；再次走到同一个科尼法场景，触发第一轮对白。正文由空白/装饰逐渐逐字出现至完整居中，确认翻到第二页、进入地图购买询问；方向键选“否”后，继续推进拒绝语和告别页，正常退出。随后再次“聆听”发起第二轮对白，确认再次逐字显示、翻页、拒绝购买、告别并返回正常界面。跨多轮 PID 保持不变。
- **回归**：Mod 菜单标题、分组、条目、数值、右侧详情与存档按钮正常中文并可点击；护符列表详情与右上已装备护符点击正常；物品栏旧骨钉标题、`PRESS`/按键图标和说明不重叠。主机纯 C 逻辑测试 55/55，既有存档恢复 Release 测试 20/20。未改 `hkgpu`、Java、DEX、游戏资产或真实存档；测试的读取均来自 Mod 快照。

## 本次热修复

### 1. Mod 菜单中文消失

- **根因**：最初 v1.0.6 在拆分本地化模块时，把 v1.0.5 已稳定使用的“每条译文一个持久 pin 的托管字符串缓存”改成了每次 `RefreshTweaksPane` 都调用 `new_managed_string` 创建临时字符串。Mod 面板约每 0.5 秒刷新一次，即使译文没有变化也会对全部克隆 TMP 标签、数值、详情和动作按钮重新赋值，导致旧字符串不断失去持久引用。还原时如果 TMP 的文本/字形缓存尚未重建，中文就没有可绘制内容；纯 ASCII 的 `>`、`1`、`|` 和标点仍由原 TMP 样式画出，正好对应事故截图的残留，也解释了为什么触摸、选中与面板布局仍正常。这个回归不在译文表、字体文件或 TMP 字体切换，而在字符串生命周期与刷新通知。
- **修复 `native/zh_l10n.c/.h`**：恢复 v1.0.5 的持久缓存 `g_tweak_cached`（普通译文）与 `g_tweak_prefixed`（`>`／空格前缀的选中行），每条译文首次需要时创建一次，用 `gchandle_new(s, 1)` 保持存活，不再每半秒分配一个临时替换对象。每次成功翻译会设置线程局部的重排标记 `g_tweak_needs_reflow`。
- **修复 `native/hkrpduo.c`**：在 `TMP_Text.set_text` 钩子返回后，调用新增的 `zh_l10n_reflow_tweak(self)`。一旦本次赋值使用了中文译文，就对接收它的 TMP 调用 `ForceMeshUpdate()`，明确重建字符、网格与可见几何。覆盖左侧行名、第二列数值、右侧标题/正文、红色删除动作以及状态按钮，避免后台返回后的脏标记遗漏。
- **修复 `native/menu_touch.c`**：真机验收时另发现 v1.0.6 的新触摸表会跳过 `Renderer.bounds` 为零的克隆 TMP，使初始面板只登记 2 行。现在使用游戏原命中逻辑所用的对象中心/轴心生成触摸框，不再以宽高非零为前提。真机初始视图的可见行目标由 2 条增至 6 条；点击第 3 个功能组的“移动速度”能选中并把值从“原版”切到“+25%”，再切回“原版”。进入存档格后单击“保存到此格”只进入“再点一次：覆盖”的二次确认，未执行覆盖。

### 2. 真机验证与限制

- 已安装并冷启动最终 hotfix APK：`v1.0.6 hotfix` 版本日志正常，`menu touch targets installed ... rows/targets=6`，未出现字段缺失、托管异常、hook 失败或致命错误日志。
- **总开关关闭时**：菜单仍完整显示总标题、分组标题、两个可用条目及右侧解释；灰显的禁用项属于原逻辑。**总开关开启时**：行名、分组、数值、详情和按钮全部高亮为可读中文；截图见交付预览。
- 修复前，事故现场截图只剩 ASCII 残留；修复候选在开启总开关后连续运行 75 秒，再按 Home 切到桌面并回到同一进程，菜单的全部中文、当前选中行、数值和右侧详情仍清晰显示。最终成品重新安装后再次验证冷启动、菜单显示、滚动到底部、存档格按钮点击，以及关闭总开关后的灰显状态。
- **回归通过**：主机纯 C 逻辑 **55 passed / 0 failed**；已有 `HKSaves.Recovery.Tests` 的 Release 可执行程序 **20 passed / 0 failed**（本机有 .NET 运行时、无 SDK，直接运行已编译测试，未重编它）。
- 最终 APK 冒烟：下屏区域标题“苍绿之径”位置正常；护符页点击指南针显示标题、正文与 1 个费用圆点；点击右上已装备指南针选择框正确移动并显示同一详情；下屏物品栏点击旧骨钉显示标题、`PRESS`／按键图标与说明，不与描述重叠。进程保持运行。
- 事故前的初版并非每次都能人工复现；本机多次滚屏、切换总开关、等待和切后台均未重现空白。根因来自 v1.0.5→初版 v1.0.6 的代码差异、事故现场 ASCII 残留与刷新时序三者一致；修复针对确定的生命周期回归，并增加逐次强制重建作为防护。未对所有 Android/设备组合做长时间压力测试。

## v1.0.6 保留的模块化与反射架构

- **动态字段解析 `native/il2cpp_reflect.c/.h`**：运行时用 `il2cpp_class_get_field_from_name` / `il2cpp_field_get_offset` 解析 51 个 `HKDualScreen` 直接字段、嵌套值类型 `Selection` 的 `kind`、`charmN`、`invKey`，以及 `PlayerData.equippedCharms`、`HKLayout.compCtrlGap` 等；字段缺失或非法时记录并安全返回，不再在各模块散落 HKDualScreen 偏移常量。
- **职责拆分**：`il2cpp_reflect` 负责 API/字段/托管辅助；`zh_l10n` 负责启动器与 Mod 文案和 CJK 字体；`dialogue_fix` 负责对白框、相机与打字机布局；`charm_item_fix` 负责护符详情/右上已装备图标和物品栏提示；`menu_touch` 负责菜单触摸目标；`hud_tutorial_fix` 负责区域标题、教程提示与齿轮锚点；`hkrpduo.c` 只保留装配、钩子分发、设置层和存档恢复；`portable/hk_logic.c/.h` 为可脱离 Android/IL2CPP 的主机逻辑。
- **未改** `hkgpu.c`、Java 启动器、DEX、字体资源、游戏资产或存档格式；此前已修的中文页签、齿轮稳定、切换动画、对白居中、教程提示、护符/物品栏布局、启动器按钮时序、画面比例/缩放均保留。
- 仍不可避免的底层 ABI：相对 `libil2cpp.so` 的 native 函数 RVA；boxed 值 +16、managed string 字符 +20、array 元素 +0x20、List 数组 +0x10/大小 +0x18 等 Unity/IL2CPP 内部布局。`menu_touch.c` 仍按运行时 `List<(Component,Renderer,int)>` 的 24 字节步长与 +8/+16 成员位置读取；`dialogue_fix.c` 仍读 TMP `textInfo +0x2D0` / `lineCount +0x2C`，`hud_tutorial_fix.c` 读 `m_transform +0x2E0`，字体桥读 `Font.m_Font +0x10`。这些不是 HKDualScreen 字段偏移，但不能跨游戏 ABI 升级直接假定不变。

## 发布文件

- APK：`HK-Dual-Souls-CN-DualScreen-v1.0.6-hotfix2.apk`，37,231,844 字节
- APK SHA-256：`dd7472fadb6556f96257ebff786fdeed0388e9f3164ba2fe96bd5fb38b3012fc`
- 包内 `lib/arm64-v8a/libhkrpduo.so`：3,009,600 字节，SHA-256 `0af00f48525a9da5f7b90685c8241cc51b1b27aa5c80f5e290f7478fd7e46306`
- `lib/arm64-v8a/libhkgpu.so`：17,152 字节，SHA-256 `feeabb0b88608100a85de7fec25211b605ef87e119c3eaf83ec216f001316257`（未改）
- `classes.dex`：195,160 字节，SHA-256 `818e55ede6124e0a552c856049b83567cf2e906e07680149fe5260d5156e601b`（未改）
- 签名证书 `CN=Dual Souls RP Duo Community Patch`，SHA-256 `268c18cff9451df38e84ff3b708a62df0c607b0fbb8e6c8006d081c6f781dacd`（与此前同签名，可覆盖）。
- `zipalign -c -p 4` 通过；ZIP 自检通过，41 项；`apksigner` 验证 APK Signature Scheme v2/v3 为 true。真机 `base.apk` 的 SHA-256 与本地成品一致。
- 配套资产：`HK-Dual-Souls-CN-DualScreen-v1.0.6-hotfix2-source.zip`、`ReleaseNotes-v1.0.6-hotfix2-zh-CN.md`、`Validation-v1.0.6-hotfix2-zh-CN.md`、`preview-01` 至 `preview-05` 真机预览图、`SHA256SUMS.txt`；以正式 Release 页面与校验表为准。
- 发布标识为 **v1.0.6-hotfix2**；Android 清单的 `versionName=1.0.3`、`versionCode=1` 沿用上游以保持覆盖安装。正式发布页：<https://github.com/willow02/dualsouls-cn-dualscreen/releases/tag/v1.0.6-hotfix2>。

## 安装与数据

- 本补丁此前同签名版本可直接覆盖安装，无需卸载或清数据；升级前仍建议备份存档。
- 上游官方原版与本补丁签名不同，不能直接覆盖；从官方原版切换可能需要卸载，会清除原应用数据。
- 包名 `igawa6.dualsouls`；应用名保持 **HK: Dual Souls**。APK 本体约 37 MB，不包含需自行导入的约 1 GB 游戏数据。

## 来源与署名

- 上游项目：[igawa6/dualsouls](https://github.com/igawa6/dualsouls)，版本 v1.0.3。
- 非官方汉化与双屏增强补丁，不表示上游作者、Team Cherry 或任何平台认可、维护或背书。
- 上游源代码适用其 [MIT 许可证](LICENSE)；游戏本体与编译代码的版权归其权利人所有。
