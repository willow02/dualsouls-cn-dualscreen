// Chinese launcher/TMP localization and validation-gated CJK fallback font.
#include <android/log.h>
#include "frida-gum.h"
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "zh_l10n.h"
#define TAG "DualSoulsRP"
#define RVA_FONT_DYNAMIC 0x03746B08ULL
#define RVA_FONT_SIZE 0x03746BBCULL
#define RVA_FONT_HASCHAR 0x03746EE0ULL
typedef struct { const char *en, *zh; } Translation;
static const Translation translations[] = {
#include "zh_strings.inc"
};
#define N_TRANSLATIONS (sizeof(translations) / sizeof(translations[0]))
static void *g_cached[N_TRANSLATIONS];
// The in-game Mod menu is a set of cloned TextMeshPro objects.  Its labels,
// values, details and state buttons are translated immediately before
// TMP_Text.set_text, only while HKDualScreen.RefreshTweaksPane is running.
static const Translation tweak_translations[] = {
#include "zh_tweak.inc"
};
#define N_TWEAK_TRANSLATIONS (sizeof(tweak_translations) / sizeof(tweak_translations[0]))
__thread int g_tweak_refresh_depth;
// The Mod pane is refreshed every half second, including when its text has
// not changed.  Keep one pinned managed replacement per translated string,
// as v1.0.5 did.  Allocating a temporary replacement for every refresh left
// TMP labels pointing at short-lived objects across GC / background-resume;
// after the regression the labels were blank while their ASCII digits and
// the layout remained live.  The persistent cache keeps the exact strings
// handed to TMP alive for the whole process.
static void *g_tweak_cached[N_TWEAK_TRANSLATIONS];
static void *g_tweak_prefixed[N_TWEAK_TRANSLATIONS][2]; // "> " selected, "  " unselected
static __thread int g_tweak_needs_reflow;
typedef struct { char *key; void *managed; } DynamicTranslation;
static DynamicTranslation g_dynamic[128];
static size_t g_dynamic_count;
static int g_font_state = 0; // 0 untried, 1 okay, -1 failed
static void *g_seen_tmp_name, *g_seen_tmp_desc, *g_area_title_logged;
void *g_area_title_tmp;
void ensure_cjk_font(void) {
  if (g_font_state != 0) return;
  g_font_state = -1;
  rp_log(TAG, "font: r3 probing existing GUI.skin.font");
  void *exc = NULL;
  void *font_class = find_class("UnityEngine", "Font");
  void *gui_class = find_class("UnityEngine", "GUI");
  void *skin_class = find_class("UnityEngine", "GUISkin");
  void *string_class = find_class("System", "String");
  if (!font_class || !gui_class || !skin_class || !string_class) {
    rp_log(TAG, "font: required classes missing (%p,%p,%p,%p)", font_class,
           gui_class, skin_class, string_class);
    return;
  }
  A.runtime_class_init(font_class);
  void *set_names = A.class_get_method(font_class, "set_fontNames", 1);
  void *get_skin = A.class_get_method(gui_class, "get_skin", 0);
  void *get_skin_font = A.class_get_method(skin_class, "get_font", 0);
  if (!set_names || !get_skin || !get_skin_font || !g_lib_base) {
    rp_log(TAG, "font: bindings missing (%p,%p,%p,base=%p)", set_names,
           get_skin, get_skin_font, (void *)g_lib_base);
    return;
  }
  exc = NULL;
  void *skin = A.runtime_invoke(get_skin, NULL, NULL, &exc);
  if (exc || !skin) { log_exception("GUI.get_skin", exc); return; }
  exc = NULL;
  void *font = A.runtime_invoke(get_skin_font, skin, NULL, &exc);
  if (exc || !font) {
    log_exception("GUISkin.get_font", exc);
    rp_log(TAG, "font: existing skin font unavailable; keeping original English UI");
    return;
  }
  void *native_font = *(void **)((char *)font + 0x10);
  if (!native_font) {
    rp_log(TAG, "font: skin font %p has no native object; not touching it", font);
    return;
  }

  typedef bool (*font_bool_t)(void *);
  typedef int (*font_int_t)(void *);
  typedef bool (*font_has_char_t)(void *, int);
  font_bool_t is_dynamic = (font_bool_t)(g_lib_base + RVA_FONT_DYNAMIC);
  font_int_t get_size = (font_int_t)(g_lib_base + RVA_FONT_SIZE);
  font_has_char_t has_char = (font_has_char_t)(g_lib_base + RVA_FONT_HASCHAR);
  rp_log(TAG, "font: original skin=%p font=%p native=%p dynamic=%d size=%d A=%d CJK=%d",
         skin, font, native_font, (int)is_dynamic(native_font), get_size(native_font),
         (int)has_char(native_font, 'A'), (int)has_char(native_font, 0x4E2D));

  static const char *names[] = {
    "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC",
    "Noto Sans CJK TC", "Noto Sans CJK JP", "Noto Sans CJK KR",
    "Noto Sans CJK HK", "Noto Sans CJK", "Noto Sans Mono CJK SC",
    "NotoSansCJK-Regular", "Noto Sans SC Regular", "Droid Sans Fallback",
    "Roboto", "sans-serif"
  };
  const size_t count = sizeof(names) / sizeof(names[0]);
  void *array = A.array_new(string_class, count);
  if (!array) { rp_log(TAG, "font: string[] allocation failed"); return; }
  // Keep the temporary managed array alive (and its elements visible to GC)
  // while the font-name setter runs.
  A.gchandle_new(array, 1);
  void **items = (void **)((char *)array + A.array_header_size());
  for (size_t i = 0; i < count; ++i) items[i] = new_managed_string(names[i]);
  void *args[1] = { array };
  exc = NULL;
  A.runtime_invoke(set_names, font, args, &exc);
  if (exc) { log_exception("Font.set_fontNames", exc); return; }

  // Leave skin.font and every GUIStyle untouched.  The engine keeps ownership
  // of the existing font texture; adding names only permits glyph fallback.
  int after_dynamic = (int)is_dynamic(native_font);
  int after_size = get_size(native_font);
  int has_latin = (int)has_char(native_font, 'A');
  int has_cjk = (int)has_char(native_font, 0x4E2D);
  rp_log(TAG, "font: existing font augmented: dynamic=%d size=%d A=%d CJK(U+4E2D)=%d",
         after_dynamic, after_size, has_latin, has_cjk);
  if (!after_dynamic || after_size <= 0 || !has_latin || !has_cjk) {
    rp_log(TAG, "font: validation failed, keeping original English text (no blank-screen risk)");
    return;
  }
  g_font_state = 1;
  rp_log(TAG, "font: CJK fallback ready on original skin font %p", font);
}

// Some HKBoot labels are composed at runtime (file sizes, slot names, mod
// counts, update banner).  They cannot be fixed-table entries.  Only strings
// already passing through GUILayout are rewritten here; saved binary data and
// internal lookup keys are never exposed to this path.
static char *replace_all(const char *src, const char *from, const char *to) {
  GString *out = g_string_new(NULL);
  const char *p = src;
  const size_t from_len = strlen(from);
  while (1) {
    const char *hit = strstr(p, from);
    if (!hit) break;
    g_string_append_len(out, p, (gssize)(hit - p));
    g_string_append(out, to);
    p = hit + from_len;
  }
  g_string_append(out, p);
  return g_string_free(out, FALSE);
}

static char *dynamic_translate(const char *utf8) {
  static const Translation pairs[] = {
    // r3 only matched whole strings.  HKBoot wraps its status line and toggle
    // descriptions in <color>/<size> rich text and prefixes the toggles with
    // an IMGUI tick, so those strings never took the exact-match path.  These
    // fragments operate only on the already-rendered launcher text.
    { "Game data ", "游戏数据：" },
    { "installed, ", "已安装，" },
    { "game data looks truncated (", "游戏数据似乎不完整（" },
    { "could not read game data (", "无法读取游戏数据（" },
    { "game data is ", "游戏数据为 " },
    { ", expected ", "，应为 " },
    { "app storage was cleared — the game data will be set up again", "应用存储曾被清除，将重新准备游戏数据" },
    { "the installed game data belongs to a different version of this app", "已安装的游戏数据属于本应用的另一个版本" },
    { "no game data installed yet", "尚未安装游戏数据" },
    { "no second screen detected on this device", "未检测到此设备的第二块屏幕" },
    { "Dual screen — ON", "双屏显示 — 已开启" },
    { "Dual screen — off, tap to enable", "双屏显示 — 已关闭，点按开启" },
    { "Dual screen — unavailable", "双屏显示 — 不可用" },
    { "Mod menu — ON", "Mod 菜单 — 已开启" },
    { "Mod menu — off, tap to enable", "Mod 菜单 — 已关闭，点按开启" },
    { "HUD, map and inventory on the bottom screen; OFF = everything on this display", "下屏显示状态栏、地图和物品栏；关闭后全部只显示在主屏" },
    { "gear on the bottom screen by the fps readout; OFF = fully vanilla", "下屏帧率读数旁的齿轮开关；关闭后完全恢复原版" },
    { "Could not reach GitHub — check your connection.", "无法连接 GitHub，请检查网络连接。" },
    { "No release information available.", "暂无可用的发布信息。" },
    { "Checking for updates…", "正在检查更新…" },
    { "Up to date (", "已是最新版本（" },
    { "Update available: ", "发现更新：" },
    { "Version ", "版本 " },
    { "<b>Slot ", "<b>存档位 " },
    { " sheets, ", " 张图集，" },
    { "  —  disabled", "  —  已停用" },
    { "Update available — <b>", "发现更新 — <b>" },
    { "you have ", "当前版本 " },
    { "tap to open the release page", "点按打开发布页面" },
  };
  char *result = NULL;
  for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
    const char *haystack = result ? result : utf8;
    if (!strstr(haystack, pairs[i].en)) continue;
    char *next = replace_all(haystack, pairs[i].en, pairs[i].zh);
    g_free(result);
    result = next;
  }
  return result;
}

void *translated_string(const char *utf8) {
  for (size_t i = 0; i < N_TRANSLATIONS; ++i) {
    if (strcmp(utf8, translations[i].en) != 0) continue;
    if (!g_cached[i]) {
      void *s = new_managed_string(translations[i].zh);
      if (s) { A.gchandle_new(s, 1); g_cached[i] = s; }
    }
    return g_cached[i];
  }
  for (size_t i = 0; i < g_dynamic_count; ++i)
    if (strcmp(utf8, g_dynamic[i].key) == 0) return g_dynamic[i].managed;
  char *zh = dynamic_translate(utf8);
  if (!zh) return NULL;
  void *s = new_managed_string(zh);
  g_free(zh);
  if (!s) return NULL;
  if (g_dynamic_count < sizeof(g_dynamic) / sizeof(g_dynamic[0])) {
    A.gchandle_new(s, 1);
    g_dynamic[g_dynamic_count].key = g_strdup(utf8);
    g_dynamic[g_dynamic_count].managed = s;
    ++g_dynamic_count;
  } else {
    // Keep the replacement alive even in the unlikely case the cache is full.
    A.gchandle_new(s, 1);
  }
  return s;
}

// TextMeshPro strings for the in-game tweak pane.  The original game keeps its
// own TMP font assets; this path never changes a font, only the text argument.
static void *pin_new_string(const char *utf8) {
  void *s = new_managed_string(utf8);
  if (s) A.gchandle_new(s, 1);
  return s;
}

void *tweak_translated_string(const char *utf8) {
  for (size_t i = 0; i < N_TWEAK_TRANSLATIONS; ++i) {
    if (strcmp(utf8, tweak_translations[i].en) != 0) continue;
    if (!g_tweak_cached[i]) g_tweak_cached[i] = pin_new_string(tweak_translations[i].zh);
    g_tweak_needs_reflow = 1;
    return g_tweak_cached[i];
  }
  // TweakRowText prefixes the selected row with "> " and others with "  ".
  // Preserve that cursor/indent while translating the row name.
  if (utf8[0] == '>' || utf8[0] == ' ') {
    if (utf8[0] != '>' && utf8[0] != ' ') return NULL;
    if (utf8[1] != ' ') return NULL;
    const char *bare = utf8 + 2;
    for (size_t i = 0; i < N_TWEAK_TRANSLATIONS; ++i) {
      if (strcmp(bare, tweak_translations[i].en) != 0) continue;
      int k = utf8[0] == '>' ? 0 : 1;
      if (!g_tweak_prefixed[i][k]) {
        GString *out = g_string_new(k == 0 ? "> " : "  ");
        g_string_append(out, tweak_translations[i].zh);
        g_tweak_prefixed[i][k] = pin_new_string(out->str);
        g_string_free(out, TRUE);
      }
      g_tweak_needs_reflow = 1;
      return g_tweak_prefixed[i][k];
    }
  }
  return NULL;
}

// The six section captions are assigned once by BuildTweaksPane, before
// RefreshTweaksPane starts.  Allow only those exact strings outside the refresh
// hook, so unrelated TMP text elsewhere in the game (for example "ON" or
// "EMPTY") is never rewritten by accident.
int is_tweak_header(const char *utf8) {
  static const char *const keys[] = {
    "GENERAL", "TRAVERSAL", "COMBAT", "CHARMS", "GEO + JOURNAL", "SAVE STATES"
  };
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
    if (strcmp(utf8, keys[i]) == 0) return 1;
  }
  return 0;
}

// Observed on the RP Duo after the r3 font fix: the bottom-screen echo of the
// room title reads "国王山" followed by a clipped sliver where "道" should be.
// It is drawn by TMProOld.TMP_Text.  r4 only raised the character limit and
// overflow mode; the user's r4 photo (including minimum zoom) proved that the
// fourth glyph was still clipped.  The clone keeps a single-line rect sized
// for about three Chinese glyphs, so r5 also disables automatic wrapping and
// lays out the title at 68% of its original size.  This is deliberately done
// before the original set_text so its normal layout/vertex update uses the
// modified fields.  It affects only the room-title clone.
// Text assignment callback adapter.  Returns a managed replacement or NULL.
void *zh_l10n_replace_tmp(void *self, void *managed_str) {
  char *utf8 = managed_to_utf8(managed_str);
  if (!utf8) return NULL;
  {
    char *oname = diagnostic_object_name(self);
    if (oname && strcmp(oname, "Text Name") == 0) g_seen_tmp_name = self;
    if (oname && strcmp(oname, "Text Desc") == 0) g_seen_tmp_desc = self;
    g_free(oname);
  }
  int in_tweaks = g_tweak_refresh_depth > 0;
  if (!in_tweaks && utf8[0]) {
    static int logged_plain;
    if (logged_plain < 4) {
      ++logged_plain;
      char *object_name = diagnostic_object_name(self);
      rp_log(TAG, "TMP text: object=%s bytes=%d", object_name ? object_name : "?", (int)strlen(utf8));
      g_free(object_name);
    }
  }
  void *zh = (in_tweaks || is_tweak_header(utf8)) ? tweak_translated_string(utf8) : NULL;
  if (!in_tweaks) {
    char *clone_name = diagnostic_object_name(self);
    if (clone_name && strcmp(clone_name, "F_AreaName") == 0) {
      g_area_title_tmp = self;
      if (g_area_title_logged != self) {
        g_area_title_logged = self;
        rp_log(TAG, "area title registered for measured right-alignment: %p (%s)", self, utf8);
      }
    }
    g_free(clone_name);
  }
  g_free(utf8);
  return zh;
}
void *zh_l10n_seen_tmp_name(void) { return g_seen_tmp_name; }
void *zh_l10n_seen_tmp_desc(void) { return g_seen_tmp_desc; }
int zh_l10n_font_ready(void) { return g_font_state == 1; }

// RefreshTweaksPane sets text via reflection.  TMP normally rebuilds its mesh
// inside set_text, but an object which missed one of those dirty notifications
// (for example after Android backgrounded the Unity surface) can keep the old
// quads until its next explicit update.  Rebuild once after every translated
// tweak assignment, then clear the per-call marker.  This covers labels, values,
// detail title/body and the state action buttons alike.
void zh_l10n_reflow_tweak(void *self) {
  if (!g_tweak_needs_reflow) return;
  g_tweak_needs_reflow = 0;
  if (!self) return;
  static void *force_fn;
  static int resolve_failed;
  if (!force_fn && !resolve_failed) {
    void *klass = find_class("TMProOld", "TMP_Text");
    if (klass) force_fn = A.class_get_method(klass, "ForceMeshUpdate", 0);
    if (!force_fn) resolve_failed = 1;
  }
  if (!force_fn) return;
  void *exc = NULL;
  A.runtime_invoke(force_fn, self, NULL, &exc);
  if (exc) log_exception("TMP_Text.ForceMeshUpdate(tweaks)", exc);
}
