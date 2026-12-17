"""Generate native/zh_tweak.inc from the upstream Tweak pane text.

The originals are parsed from the C# file so newlines and punctuation match
the compiled 1.0.3 strings exactly.  Only displayed text is translated.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "Assets/HKDualScreen.Bottom.Tweaks.cs"
OUT = ROOT / "native/zh_tweak.inc"

text = SRC.read_text(encoding="utf-8")

# Plain labels used by TweakRowText, and their translations.  TweakRowText
# adds "> " or "  "; the native code preserves that prefix separately.
row_zh = {
    "MASTER": "总开关",
    "SKINS (MODS)": "外观（Mod）",
    "RESET ALL TWEAKS": "重置全部修改",
    "CHARMS ANYWHERE": "随处装卸护符",
    "CHARM COSTS": "护符槽消耗",
    "UNLIMITED SLOTS": "无限护符槽",
    "NAIL DAMAGE": "骨钉伤害",
    "DAMAGE RECEIVED": "承受伤害",
    "UNLIMITED SOUL": "无限灵魂",
    "RUN SPEED": "移动速度",
    "BENCH TELEPORT": "长椅传送",
    "AUTO-MAP": "自动地图",
    "BUILT-IN COMPASS": "内置指南针",
    "BUILT-IN GEO MAGNET": "内置吉欧引力石",
    "JOURNAL: ONE KILL": "图鉴：一击收录",
    "KEEP GEO ON DEATH": "死亡保留吉欧",
    "ONE-HIT KILLS": "一击必杀",
    "DAMAGE CAP": "伤害上限",
    "ENEMY HP BARS": "敌人血条",
    "DAMAGE NUMBERS": "伤害数字",
    "BOSS RETRY": "首领重试",
    "SECRET RADAR": "秘密雷达",
    "FAST TRANSITIONS": "快速转场",
    "BLACK BACKGROUND": "纯黑背景",
    "GEO ×N": "吉欧倍率",
}
rows = dict(re.findall(r'case (TW_[A-Z0-9]+): return sel \+ "([^"]+)";', text))
assert len(rows) == len(row_zh) == 25

# Titles that differ from their row label.
extra_titles = {"SKINS": "外观", "GEO MAGNET": "吉欧引力石"}

# Section captions are assigned once, in BuildTweaksPane, before the first
# RefreshTweaksPane call.  The native hook recognizes these six exact strings
# without widening translation to unrelated TMP text.
header_zh = {
    "GENERAL": "通用",
    "TRAVERSAL": "探索与移动",
    "COMBAT": "战斗",
    "CHARMS": "护符",
    "GEO + JOURNAL": "吉欧与图鉴",
    "SAVE STATES": "存档格",
}
headers = re.findall(r'case -10[1-6]: return "([^"]+)";', text)
assert len(headers) == len(header_zh) == 6

body_zh = {
    "TW_MASTER": "所有游戏性修改的\n总开关。关闭后立即\n全部恢复原版。",
    "TW_SKINS": "对应启动器的外观页\n——即使关闭 Mod 菜单\n外观仍会生效。\n要使用外观，请先在\n启动器中启用一个。",
    "TW_RESET": "所有修改恢复为原版\n默认值。保留总开关、\n外观及存档格。",
    "TW_CHARMSANY": "可随时从物品栏\n装卸护符，无需长椅。",
    "TW_CHARMCOST": "原版、全 1 槽或免费。\n原始数值按存档记录，\n并可精确还原。",
    "TW_UNLCHARMS": "可装备所有护符；\n不会触发超载。\n超载时关闭此功能：\n效果保留到下次坐椅。",
    "TW_NAIL": "×1 ×2 ×3 ×5——按你\n实际骨钉等级重新\n计算，可精确还原。",
    "TW_DMGRECV": "不掉面具：受击仍会\n击退并有无敌帧，\n但面具立即回满。\n无敌：攻击完全穿过。",
    "TW_RUN": "原版、+25% 或 +50%。\n始终奔跑时的步行\n速度也会提升。",
    "TW_BENCHTP": "在地图上点按长椅\n标记即可传送——\n再次点按标记确认。\n仅限你至少坐过一次\n的长椅。",
    "TW_AUTOMAP": "进入房间时自动显示\n地图，无需羽毛笔。\n已揭示的房间会保留。",
    "TW_COMPASS": "无需装备任性指南针\n也能显示位置。\n（强制零槽消耗）",
    "TW_MAGNET": "无需装备贪婪护符\n也能吸取吉欧。\n（强制零槽消耗）",
    "TW_JOURNAL": "猎人日志的条目\n在首次击杀后即完成。",
    "TW_KEEPGEO": "死亡不会损失吉欧\n——重生后全额返还，\n暗影不会持有吉欧。",
    "TW_SOUL": "灵魂槽会自动保持\n充满——随时可治疗、\n施放法术。使用游戏\n自身的回充效果\n（灵魂球有动画）。",
    "TW_ONEHIT": "普通敌人一击死亡。\n不包括首领。关闭后\n恢复其当前生命值。",
    "TW_DMGCAP": "每次受击最多损失\n1 个面具——双倍伤害\n的敌人和尖刺也受限。\n（修改了游戏代码）",
    "TW_GEOMUL": "拾取吉欧的倍率\n×1 ×2 ×5 ×10。\n（修改了游戏代码）",
    "TW_HPBARS": "主屏上每个敌人的\n头顶会显示一条\n小血条。",
    "TW_DMGNUM": "漂浮数字显示每次\n命中造成的伤害。",
    "TW_BOSSRETRY": "进入首领房时自动\n保存练习状态；死亡后\n会直接回到竞技场，\n无需再跑长椅。",
    "TW_RADAR": "脉动的标记会提示\n当前房间内可破坏的\n墙壁和会塌陷的地面。",
    "TW_BLACKBG": "下屏使用纯黑背景，\n不显示主屏的暗淡\n镜像画面。",
    "TW_FASTTRANS": "房间切换以 2.5 倍速\n运行——淡入淡出、\n加载与走入房间的\n时间都更短。",
}

detail_re = re.compile(r'case (TW_[A-Z0-9]+): return \("([^"]+)", "([^"]+)"([^;]*)\);')
details = {}
for m in detail_re.finditer(text):
    key, title, body, suffix = m.groups()
    # Source uses C# \n escapes; runtime strings contain real newlines.
    runtime_body = body.replace("\\n", "\n")
    if "+ TAP" in suffix:
        runtime_body += "\n\n<alpha=#88>Tap the row again\nto change."
    details[key] = (title, runtime_body, "reset" if "+ TAP" not in suffix else "change")
assert len(details) == len(body_zh) == 25

entries = []
seen = set()


def add(en, zh):
    if en in seen:
        return
    if not en:
        return
    seen.add(en)
    entries.append((en, zh))


for key, title in rows.items():
    add(title, row_zh[title])
for en, zh in extra_titles.items():
    add(en, zh)
for en in headers:
    add(en, header_zh[en])
for key, (title, original, suffix) in details.items():
    add(title, extra_titles.get(title) or row_zh.get(title, title))
    translated = body_zh[key]
    if suffix == "reset":
        translated += "\n\n<alpha=#88>再次点按此行即可重置。"
    elif suffix == "change":
        translated += "\n\n<alpha=#88>再次点按此行\n即可修改。"
    add(original, translated)
for n in range(1, 5):
    title = f"STATE {n}"
    add(title, f"存档格 {n}")
    for holding in (True, False):
        st = "有一份快照。" if holding else "为空。"
        original = (
            f"Slot {n} {'holds a snapshot.' if holding else 'is empty.'}\n"
            "LOAD replaces current\nprogress. Works with\nMASTER off.\n"
            "<alpha=#88>Buttons below confirm\non a second tap."
        )
        translated = (
            f"存档格 {n} {st}\n"
            "读取会替换当前进度。\n总开关关闭时也可用。\n"
            "<alpha=#88>下方按钮需再次点按确认。"
        )
        # The source builds the first sentence with a ternary, so reconstruct
        # its exact single-line form before comparing with the parsed string.
        add(original, translated)

values = {
    "ON": "开启",
    "OFF": "关闭",
    "NONE": "无",
    "VANILLA": "原版",
    "ALL 1": "全部 1 槽",
    "FREE": "免费",
    "NO MASK LOSS": "不掉面具",
    "INVINCIBLE": "无敌",
    "1 MASK MAX": "上限 1 面具",
    "SAVED": "已保存",
    "EMPTY": "空",
}
for en, zh in values.items():
    add(en, zh)

actions = {
    "[ SAVE HERE ]": "[ 保存到此格 ]",
    "> TAP AGAIN: SAVE": "> 再点一次：保存",
    "> TAP AGAIN: OVERWRITE": "> 再点一次：覆盖",
    "[ LOAD ]": "[ 读取 ]",
    "[ LOAD ] (empty)": "[ 读取 ]（空）",
    "> TAP AGAIN: LOAD": "> 再点一次：读取",
    "[ DELETE ]": "[ 删除 ]",
    "[ DELETE ] (empty)": "[ 删除 ]（空）",
    "> TAP AGAIN: DELETE": "> 再点一次：删除",
}
for en, zh in actions.items():
    add(en, zh)


def cstr(value):
    return (
        value.replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("\n", "\\n")
        .replace("\r", "\\r")
    )


OUT.write_text(
    "// Generated by tools/gen_tweak_translations.py. Display strings only.\n"
    + "\n".join(f'  {{ "{cstr(en)}", "{cstr(zh)}" }},' for en, zh in entries)
    + "\n",
    encoding="utf-8",
    newline="\n",
)
print(f"wrote {len(entries)} entries, {OUT.stat().st_size} bytes to {OUT}")
