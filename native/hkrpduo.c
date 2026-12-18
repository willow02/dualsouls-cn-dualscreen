// RP Duo adaptation agent for HK: Dual Souls 1.0.3 (ARM64 IL2CPP).
// Loaded from UnityPlayerActivity.onCreate before Unity starts.  This is an
// independent, source-available patch: it changes no original game files.
#include <jni.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <android/log.h>
#include "frida-gum.h"
#include "save_recovery.h"
#include "rp_log.h"

#define TAG "DualSoulsRP"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)

// RVAs below are for the official ARM64 1.0.3 APK (versionCode 1).  The
// launcher refuses mismatched OBBs; this patch refuses any other APK.
#define RVA_LABEL_STRING   0x036B1A9CULL
#define RVA_BUTTON_STRING  0x036B1E00ULL
#define RVA_ENSURE_STYLES  0x01B353CCULL
#define RVA_BOOT           0x01B31F38ULL
#define RVA_START_GAME     0x01B34D48ULL
// HK ships the older TextMeshPro assembly (TMProOld). The newer TMPro copy
// in the APK is not the renderer used by the bottom-screen HUD or Tweak pane.
// Confirmed by script.json (TMProOld.TMP_Text$$set_text) and Hud.cs.
#define RVA_TMP_OLD_SET_TEXT 0x01CF4118ULL
#define RVA_TWEAK_REFRESH  0x01B2254CULL
// r8: bottom-screen pane slide and retained HUD positioning diagnostics.
#define RVA_APPLY_COMPANION_CAMERA 0x01AFE058ULL
#define RVA_TAB_SLIDE_TICK 0x01AF6954ULL
// Native accessors on the same pinned UnityEngine.Font object.  Calling the
// injected accessors avoids relying on return-value boxing in runtime_invoke.
#define RVA_FONT_DYNAMIC   0x03746B08ULL
#define RVA_FONT_SIZE      0x03746BBCULL
#define RVA_FONT_HASCHAR   0x03746EE0ULL

typedef void* (*domain_get_t)(void);
typedef void* (*domain_get_assemblies_t)(void*, size_t*);
typedef void* (*assembly_get_image_t)(void*);
typedef void* (*class_from_name_t)(void*, const char*, const char*);
typedef void* (*class_get_method_t)(void*, const char*, int);
typedef void* (*object_new_t)(void*);
typedef void* (*string_new_t)(const char*);
typedef void* (*array_new_t)(void*, size_t);
typedef size_t (*array_header_size_t)(void);
typedef void* (*runtime_invoke_t)(void*, void*, void**, void**);
typedef uint32_t (*gchandle_new_t)(void*, int);
typedef void (*runtime_class_init_t)(void*);
typedef void (*format_exception_t)(void*, char*, int);

typedef struct {
  void *handle;
  domain_get_t domain_get;
  domain_get_assemblies_t domain_get_assemblies;
  assembly_get_image_t assembly_get_image;
  class_from_name_t class_from_name;
  class_get_method_t class_get_method;
  object_new_t object_new;
  string_new_t string_new;
  array_new_t array_new;
  array_header_size_t array_header_size;
  runtime_invoke_t runtime_invoke;
  gchandle_new_t gchandle_new;
  runtime_class_init_t runtime_class_init;
  format_exception_t format_exception;
} Il2CppApi;
static Il2CppApi A;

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
static void *g_tweak_cached[N_TWEAK_TRANSLATIONS];
static void *g_tweak_prefixed[N_TWEAK_TRANSLATIONS][2]; // "> " selected, "  " unselected
static __thread int g_tweak_refresh_depth;
typedef struct { char *key; void *managed; } DynamicTranslation;
static DynamicTranslation g_dynamic[128];
static size_t g_dynamic_count;
static int g_font_state = 0; // 0 untried, 1 okay, -1 failed
static int g_recovery_state = 0;
static GumInterceptor *g_interceptor;
static uintptr_t g_lib_base;
static JavaVM *g_vm;

// Written by RpDuoDisplaySettings (Java) before the game starts; read by
// libhkgpu.so every frame.  Defaults are the r3 aspect-preserving fit.
static volatile int g_display_mode = 0, g_display_zoom = 100;
static volatile int g_display_dx = 0, g_display_dy = 0;
// 0 = automatic (the original 1240:1080 HUD texture), 1 = 4:3, 2 = 3:2,
// 3 = 16:10, 4 = 16:9.  This changes only the output viewport requested from
// libhkgpu; it does not alter the game's logical 1240x1080 layout.
static volatile int g_display_aspect = 0;
static int g_settings_hidden_logged;
static int g_settings_shown;
static jclass g_settings_class;

JNIEXPORT void JNICALL
Java_com_radit_hkaux_RpDuoDisplaySettings_nativeConfigure(JNIEnv *env, jclass cls,
                                                          jint mode, jint zoom,
                                                          jint dx, jint dy,
                                                          jint aspect) {
  if (env && cls && !g_settings_class) {
    // Cache the application class while Java is calling us.  A later FindClass
    // from the Unity render thread could resolve against a different class
    // loader and miss this small injected class.
    g_settings_class = (jclass)(*env)->NewGlobalRef(env, cls);
  }
  if (mode < 0 || mode > 2) mode = 0;
  if (zoom < 50 || zoom > 200) zoom = 100;
  if (dx < -500 || dx > 500) dx = 0;
  if (dy < -500 || dy > 500) dy = 0;
  if (aspect < 0 || aspect > 4) aspect = 0;
  g_display_mode = mode; g_display_zoom = zoom;
  g_display_dx = dx; g_display_dy = dy;
  g_display_aspect = aspect;
  rp_log(TAG, "display settings: mode=%d zoom=%d dx=%d dy=%d aspect=%d",
         (int)mode, (int)zoom, (int)dx, (int)dy, (int)aspect);
}

// Pulled in by libhkgpu.so through dlsym(RTLD_DEFAULT, ...).  Four plain ints
// avoid sharing a C++ ABI or a struct layout with the GPU thread.
__attribute__((visibility("default"), used))
void hkrpduo_get_display_config(int *mode, int *zoom, int *dx, int *dy) {
  if (mode) *mode = g_display_mode;
  if (zoom) *zoom = g_display_zoom;
  if (dx) *dx = g_display_dx;
  if (dy) *dy = g_display_dy;
}

// r5 adds the selectable output aspect ratio without changing the old symbol.
__attribute__((visibility("default"), used))
void hkrpduo_get_display_config2(int *mode, int *zoom, int *dx, int *dy,
                                 int *aspect) {
  hkrpduo_get_display_config(mode, zoom, dx, dy);
  if (aspect) *aspect = g_display_aspect;
}

static void log_exception(const char *where, void *ex) {
  if (!ex) return;
  if (!A.format_exception) { rp_log(TAG, "%s: managed exception %p", where, ex); return; }
  char buf[512] = {0};
  A.format_exception(ex, buf, (int)sizeof(buf) - 1);
  rp_log(TAG, "%s: managed exception: %.480s", where, buf);
}

static void *find_class(const char *ns, const char *name) {
  size_t n = 0;
  void **assemblies = (void **)A.domain_get_assemblies(A.domain_get(), &n);
  if (!assemblies) return NULL;
  for (size_t i = 0; i < n; ++i) {
    void *image = A.assembly_get_image(assemblies[i]);
    if (!image) continue;
    void *klass = A.class_from_name(image, ns, name);
    if (klass) return klass;
  }
  return NULL;
}

static char *managed_to_utf8(void *str) {
  if (!str) return NULL;
  // Il2CppString: object(16), int32 length, UTF-16 code units.
  const uint32_t len = *(const uint32_t *)((const char *)str + 16);
  const gunichar2 *chars = (const gunichar2 *)((const char *)str + 20);
  return g_utf16_to_utf8(chars, (glong)len, NULL, NULL, NULL);
}

// Diagnostics only: read the UnityEngine.Object name of a TMP component.
// This distinguishes the HKDualScreen clone ("F_AreaName") from the game's
// original map labels, which share the same TMP class and text setter.
static char *diagnostic_object_name(void *obj) {
  static void *get_name;
  if (!get_name) {
    void *klass = find_class("UnityEngine", "Object");
    if (klass) get_name = A.class_get_method(klass, "get_name", 0);
  }
  if (!get_name || !obj) return NULL;
  void *exc = NULL;
  void *managed = A.runtime_invoke(get_name, obj, NULL, &exc);
  if (exc || !managed) return NULL;
  return managed_to_utf8(managed);
}

// Read-only geometry helpers for the r8 animation diagnostics/fix. These are
// ordinary managed getters on objects already supplied by the game (Camera,
// Transform, Renderer). They do not dereference guessed offsets inside Unity.
static void *component_transform(void *component) {
  static void *get_transform;
  if (!get_transform) {
    void *klass = find_class("UnityEngine", "Component");
    if (klass) get_transform = A.class_get_method(klass, "get_transform", 0);
  }
  if (!get_transform || !component) return NULL;
  void *exc = NULL;
  void *result = A.runtime_invoke(get_transform, component, NULL, &exc);
  return exc ? NULL : result;
}

static void *gameobject_transform(void *game_object) {
  static void *get_transform;
  if (!get_transform) {
    void *klass = find_class("UnityEngine", "GameObject");
    if (klass) get_transform = A.class_get_method(klass, "get_transform", 0);
  }
  if (!get_transform || !game_object) return NULL;
  void *exc = NULL;
  void *result = A.runtime_invoke(get_transform, game_object, NULL, &exc);
  return exc ? NULL : result;
}

static int transform_world_position(void *tr, float out[3]) {
  static void *get_position;
  if (!get_position) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) get_position = A.class_get_method(klass, "get_position", 0);
  }
  if (!get_position || !tr) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_position, tr, NULL, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 3);
  return 1;
}

static int transform_set_world_position(void *tr, const float pos[3]) {
  static void *set_position;
  if (!set_position) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) set_position = A.class_get_method(klass, "set_position", 1);
  }
  if (!set_position || !tr) return 0;
  float value[3] = { pos[0], pos[1], pos[2] };
  void *args[1] = { value };
  void *exc = NULL;
  A.runtime_invoke(set_position, tr, args, &exc);
  return exc == NULL;
}

// Convert a point from a Transform's local space to world space.  TMP's
// get_textBounds returns a local-space Bounds; TransformPoint is what the
// game's own TryTmpGlyphBoundsWorld uses before laying out cloned details.
static int transform_point(void *tr, const float point[3], float out[3]) {
  static void *transform_point_fn;
  if (!transform_point_fn) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) transform_point_fn = A.class_get_method(klass, "TransformPoint", 1);
  }
  if (!transform_point_fn || !tr) return 0;
  float value[3] = { point[0], point[1], point[2] };
  void *args[1] = { value };
  void *exc = NULL;
  void *boxed = A.runtime_invoke(transform_point_fn, tr, args, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 3);
  return 1;
}

static int transform_child_count(void *tr) {
  static void *get_count;
  if (!get_count) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) get_count = A.class_get_method(klass, "get_childCount", 0);
  }
  if (!get_count || !tr) return -1;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_count, tr, NULL, &exc);
  if (exc || !boxed) return -1;
  return *(int *)((char *)boxed + 16);
}

static void *transform_get_child(void *tr, int index) {
  static void *get_child;
  if (!get_child) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) get_child = A.class_get_method(klass, "GetChild", 1);
  }
  if (!get_child || !tr) return NULL;
  int arg = index;
  void *args[1] = { &arg };
  void *exc = NULL;
  return A.runtime_invoke(get_child, tr, args, &exc);
}

static int renderer_world_bounds(void *renderer, float out[6]) {
  static void *get_bounds;
  if (!get_bounds) {
    void *klass = find_class("UnityEngine", "Renderer");
    if (klass) get_bounds = A.class_get_method(klass, "get_bounds", 0);
  }
  if (!get_bounds || !renderer) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_bounds, renderer, NULL, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 6);
  return 1;
}

static int tmp_text_set_alpha(void *text, float alpha) {
  static void *set_alpha;
  if (!set_alpha) {
    void *klass = find_class("TMProOld", "TMP_Text");
    if (klass) set_alpha = A.class_get_method(klass, "set_alpha", 1);
  }
  if (!set_alpha || !text) return 0;
  float value = alpha;
  void *args[1] = { &value };
  void *exc = NULL;
  A.runtime_invoke(set_alpha, text, args, &exc);
  return exc == NULL;
}

static int camera_orthographic_size(void *camera, float *out) {
  static void *get_size;
  if (!get_size) {
    void *klass = find_class("UnityEngine", "Camera");
    if (klass) get_size = A.class_get_method(klass, "get_orthographicSize", 0);
  }
  if (!get_size || !camera) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_size, camera, NULL, &exc);
  if (exc || !boxed) return 0;
  *out = *(float *)((char *)boxed + 16);
  return 1;
}

static int camera_aspect(void *camera, float *out) {
  static void *get_aspect;
  if (!get_aspect) {
    void *klass = find_class("UnityEngine", "Camera");
    if (klass) get_aspect = A.class_get_method(klass, "get_aspect", 0);
  }
  if (!get_aspect || !camera) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_aspect, camera, NULL, &exc);
  if (exc || !boxed) return 0;
  *out = *(float *)((char *)boxed + 16);
  return 1;
}

// Read a Vector3-returning Transform property (localScale / lossyScale) for
// the dialogue-name layout probe.  The value is boxed by IL2CPP; its three
// floats start after the object header, just like the position helper above.
static int transform_vec3_get(void *tr, const char *method_name, void **cache, float out[3]) {
  if (!tr) return 0;
  if (!*cache) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) *cache = A.class_get_method(klass, method_name, 0);
  }
  if (!*cache) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(*cache, tr, NULL, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 3);
  return 1;
}

static int tmp_preferred_width(void *text, float *out) {
  static void *get_width;
  if (!text) return 0;
  if (!get_width) {
    void *klass = find_class("TMProOld", "TMP_Text");
    if (klass) get_width = A.class_get_method(klass, "get_preferredWidth", 0);
  }
  if (!get_width) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_width, text, NULL, &exc);
  if (exc || !boxed) return 0;
  *out = *(float *)((char *)boxed + 16);
  return 1;
}

static int tmp_text_bounds(void *text, float out[6]) {
  static void *get_bounds_fn;
  if (!text) return 0;
  if (!get_bounds_fn) {
    void *klass = find_class("TMProOld", "TMP_Text");
    if (klass) get_bounds_fn = A.class_get_method(klass, "get_bounds", 0);
  }
  if (!get_bounds_fn) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_bounds_fn, text, NULL, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 6);
  return 1;
}

static int tmp_text_tight_bounds(void *text, float out[6]) {
  static void *get_text_bounds_fn;
  if (!text) return 0;
  if (!get_text_bounds_fn) {
    void *klass = find_class("TMProOld", "TMP_Text");
    if (klass) get_text_bounds_fn = A.class_get_method(klass, "get_textBounds", 0);
  }
  if (!get_text_bounds_fn) return 0;
  void *exc = NULL;
  void *boxed = A.runtime_invoke(get_text_bounds_fn, text, NULL, &exc);
  if (exc || !boxed) return 0;
  memcpy(out, (char *)boxed + 16, sizeof(float) * 6);
  return 1;
}

static void *new_managed_string(const char *utf8) {
  if (!A.string_new || !utf8) return NULL;
  return A.string_new(utf8);
}

// ------------- GUI translation + dynamic OS CJK font ------------------------
// HKBoot's labels/buttons are GUILayout.Label(string,GUIStyle,options) and
// GUILayout.Button(string,GUIStyle,options).  Replacing their text argument
// before the original IMGUI method runs preserves layout, hit testing and all
// launcher logic.  Only strings present in our fixed dictionary are replaced;
// internal keys, log strings and save data never pass through this hook.
//
// r2 created a fresh `new Font()` and assigned it to the skin.  An unattached
// Font has no valid texture/size yet; the result was a live but completely
// blank launcher, including all English text.  r3 instead augments the
// already working engine GUI.skin.font with CJK fallback names.  It keeps the
// original Font instance and never replaces the skin's font.
static void ensure_cjk_font(void) {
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
  if (!array) { LOGW("font: string[] allocation failed"); return; }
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

static void *translated_string(const char *utf8) {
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
// Cached managed strings are pinned so a GC cannot collect a value while a
// cloned label still references it.
static void *pin_new_string(const char *utf8) {
  void *s = new_managed_string(utf8);
  if (s) A.gchandle_new(s, 1);
  return s;
}

static void *tweak_translated_string(const char *utf8) {
  for (size_t i = 0; i < N_TWEAK_TRANSLATIONS; ++i) {
    if (strcmp(utf8, tweak_translations[i].en) != 0) continue;
    if (!g_tweak_cached[i]) g_tweak_cached[i] = pin_new_string(tweak_translations[i].zh);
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
      return g_tweak_prefixed[i][k];
    }
  }
  return NULL;
}

// The six section captions are assigned once by BuildTweaksPane, before
// RefreshTweaksPane starts.  Allow only those exact strings outside the refresh
// hook, so unrelated TMP text elsewhere in the game (for example "ON" or
// "EMPTY") is never rewritten by accident.
static int is_tweak_header(const char *utf8) {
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
// TMProOld field offsets are from TypeDefIndex 1561 in the official dump.
static void *g_repaired_titles[16];
static int g_repaired_title_count;
static void *g_area_title_tmp;

static int title_already_repaired(void *self) {
  for (int i = 0; i < g_repaired_title_count; ++i)
    if (g_repaired_titles[i] == self) return 1;
  return 0;
}

static void repair_clipped_location(void *self, const char *utf8) {
  (void)utf8;
  if (!self) return;
  // Keep the game's original text settings.  The actual right-alignment bug
  // is in HKDualScreen.PositionHudStrip: its cached Renderer is absent for
  // this cloned TMP label, so anHalfW is zero and the title is positioned as
  // if its centre were its right edge.  We measure the TMP bounds after each
  // HUD layout update and move that same transform left (see on_leave).
  static void *last_logged;
  if (last_logged != self) {
    last_logged = self;
    rp_log(TAG, "area title registered for measured right-alignment: %p (%s)", self, utf8);
  }
}

typedef enum { HOOK_LABEL = 1, HOOK_BUTTON = 2, HOOK_FONT = 3, HOOK_BOOT = 4,
 HOOK_START_GAME = 5, HOOK_TMP_TEXT = 6, HOOK_TWEAK_REFRESH = 7,
  HOOK_HUD_LAYOUT = 8, HOOK_APPLY_CAMERA = 9, HOOK_TAB_SLIDE = 10,
  HOOK_ANY_RENDERER = 11, HOOK_EFFECTIVE_ALPHA = 12,
  HOOK_CENTER_DIALOGUE = 13, HOOK_POLL_TOUCH = 14,
  HOOK_POLL_ITEM_TAP = 15 } HookId;

// HKDualScreen object offsets (official dump, TypeDefIndex 10287).
#define HKD_ATTR_CAMERA       0x458
#define HKD_FRAME_ROOT        0xD0
#define HKD_STATS_RENDERER    0x288
#define HKD_FPS_HALF_MAX      0x2FC
#define HKD_TWEAKS_OPEN       0x734
#define HKD_GEAR_TRANSFORM    0x738
#define HKD_GEAR_ANCHOR       0x750
#define HKD_GEAR_HEIGHT       0x75C
#define HKD_GEAR_ANCHOR_OK    0x760
#define HKD_SLIDE_OUT         0x170
#define HKD_SLIDE_T           0x178
#define HKD_SLIDE_DIR         0x17C
#define HKD_SLIDE_START_CAM   0x180
#define HKD_SLIDE_CAM_VALID   0x18C
#define HKD_DLG_RENDERERS     0x318
#define HKD_DLG_TMP           0x330
#define HKD_DLG_RECT          0x340
#define HKD_DLG_NAME_CLONE    0x3A0
#define HKD_DLG_NAME_TMPS     0x3B0
#define HKD_PROMPT_CAMERA     0x450
#define HKD_DLG_NAME_ROUTED   0x8E8
#define HKD_DLG_OPEN          0x8C8

static float g_prev_camera_position[3];
static int g_prev_camera_position_ok;
static int g_slide_diag_samples;
static int g_gear_diag_logs;
static int g_gear_probe_logs;
static int g_gear_fix_logs;
static void *g_hud_diag_self;
static void *g_poll_diag_self;
static void *g_slide_diag_self;
static void *g_dlg_diag_self;
static void *g_seen_tmp_name, *g_seen_tmp_desc;
// PollItemTap(this, float nx, float ny) receives its two scalar arguments in
// the ARM64 vector registers.  Remember them on entry, after the original
// method returns, so the equipped-icon row (which is built on frameRoot and is
// not part of paneClone) can take part in its hit-testing.
static void *g_item_tap_self;
static float g_item_tap_nx, g_item_tap_ny;
// The original name card is animated upwards while its box opens.  Our
// bottom-screen clone copies those positions, and a transient empty TMP
// measurement adds one tiny/sunken frame of its own.  Keep the clone hidden
// until its on-screen geometry has settled, then let it appear directly at its
// final top-left anchor.  Hide by TMP alpha, NOT renderer.enabled: the layout
// uses enabled renderer bounds, so disabling them would corrupt its own fit.
static void *g_dlg_name_seen_clone;
static int g_dlg_name_phase;          // 0 = not active, 1 = settling/hidden, 2 = shown
static int g_dlg_name_stable;
static int g_dlg_name_prev_valid;
static float g_dlg_name_prev_screen[2], g_dlg_name_prev_scale;
static int g_dlg_name_gate_logs;
static float g_gear_last_s, g_gear_last_x, g_gear_last_y, g_gear_last_half;
static int g_gear_last_open = -1;
static void *g_gear_last_frame_root;
static int g_gate_depth, g_gate_fix_logs;
static void *g_gate_root, *g_gate_renderer;
static int g_dlg_frame_active;
static void *g_dlg_text_object;
static int g_dlg_text_phase;       // 0 = new, 1 = holding first glyphs, 2 = shown
static int g_dlg_text_hold_calls;
static int g_dlg_text_logs;

// NPC dialogue.  Upstream CenterDialogue centres its prompt camera on
// the union of every renderer below the box, including TMP's generated text
// renderer ("New Game Object").  While a line is revealed that renderer's
// left edge is fixed and its bounds grow to the right, so the camera glides
// right and settles with the ornaments to the right of the final text.
//
// The ornament axis is constant (Fleur Top / Fleur Bot are fixed art).  Keep
// the camera on that axis.  At the first visible glyph, TMP's textBounds gives
// the complete wrapped paragraph (stable throughout the typewriter reveal),
// so the rect is centred once on that box and the game types in place.  A
// single-line inscription uses its ordinary bounds plus the measured trailing
// advance-space compensation.  This also works for the same TMP object when
// the player leaves and starts another conversation.
static void stabilize_dialogue_frame(void *self) {
  if (!self) return;
  if (!*(unsigned char *)((char *)self + HKD_DLG_OPEN)) {
    g_dlg_frame_active = 0;
    g_dlg_text_object = NULL;
    g_dlg_text_phase = 0;
    g_dlg_text_hold_calls = 0;
    return;
  }
  void *tmp = *(void **)((char *)self + HKD_DLG_TMP);
  void *rect = *(void **)((char *)self + HKD_DLG_RECT);
  void *cam = *(void **)((char *)self + HKD_PROMPT_CAMERA);
  void *arr = *(void **)((char *)self + HKD_DLG_RENDERERS);
  if (!tmp || !rect || !cam || !arr) return;
  const int n = *(int *)((char *)arr + 0x18);
  if (n <= 0 || n > 256) return;
  if (g_dlg_text_object != tmp) {
    g_dlg_text_object = tmp;
    g_dlg_text_phase = 0;
    g_dlg_text_hold_calls = 0;
  }

  void **items = (void **)((char *)arr + 0x20);
  float frame_x = 0.0f;
  int have_frame = 0;
  for (int i = 0; i < n; ++i) {
    void *rr = items[i];
    if (!rr) continue;
    char *name = diagnostic_object_name(rr);
    if (!name) continue;
    float b[6] = {0};
    if (strcmp(name, "Fleur Top") == 0 && renderer_world_bounds(rr, b)) {
      frame_x = b[0];
      have_frame = 1;
    }
    g_free(name);
  }
  if (!have_frame) return;

  float old_cam[3] = {0}, cam_pos[3] = {0};
  void *cam_t = component_transform(cam);
  if (!cam_t || !transform_world_position(cam_t, old_cam)) return;
  memcpy(cam_pos, old_cam, sizeof(cam_pos));
  const float cam_delta = frame_x - old_cam[0];
  int moved_cam = 0, moved_name = 0, aligned = 0;
  float pref = 0.0f;
  const int have_pref = tmp_preferred_width(tmp, &pref) && pref > 0.01f && pref < 200.0f;

  // The game's typewriter advances maxVisibleCharacters, which changes TMP's
  // ordinary bounds every time another glyph appears.  Positioning from those
  // bounds therefore has to chase a moving target.  TMP_Text.textBounds, by
  // contrast, describes the complete typeset paragraph immediately when its
  // first glyph becomes visible, and stays constant as the text is revealed.
  // Center that box once: the original game can then type in place.
  float layout_width = 0.0f, layout_cx = 0.0f;
  float tight_width = 0.0f, tight_cx = 0.0f;
  int wrapped = 0;
  if (have_pref) {
    float tb[6] = {0}, tight[6] = {0};
    if (tmp_text_bounds(tmp, tb)) {
      layout_width = tb[3] * 2.0f;
      layout_cx = tb[0];
    }
    if (tmp_text_tight_bounds(tmp, tight) &&
        tight[3] * 2.0f > 0.5f && tight[3] * 2.0f < 100.0f) {
      tight_cx = tight[0];
      tight_width = tight[3] * 2.0f;
    }
    void *tinfo = *(void **)((char *)tmp + 0x2D0);
    int line_count = tinfo ? *(int *)((char *)tinfo + 0x2C) : 0;
    wrapped = line_count > 1 && tight_width > 0.5f;
  }

  if (have_pref && layout_width > 0.5f && tight_width > 0.5f) {
    float rp[3] = {0};
    if (transform_world_position(rect, rp)) {
      // Wrapped dialogue has a symmetric textBounds box.  A single-line ink
      // inscription has trailing advance space; retain the measured bias of
      // that one-line layout so its visible strokes, not just its box, center.
      float bias = wrapped ? 0.0f : layout_width * 0.1244f;
      float measured_cx = wrapped ? tight_cx : layout_cx;
      float final_cx = rp[0] + measured_cx;
      float shift = frame_x + bias - final_cx;
      if (fabsf(shift) <= 0.0001f) {
        aligned = 1;
      } else if (fabsf(shift) < 30.0f) {
        rp[0] += shift;
        aligned = transform_set_world_position(rect, rp);
      }
    }
  }

  // preferredWidth/textBounds are both unavailable for the first few engine
  // callbacks.  Hold only those initial zero-glyph states with TMP alpha (the
  // game's own control), then restore it on the first glyph's callback.  No
  // finished paragraph is ever held back from the typewriter.
  if (g_dlg_text_phase != 2) {
    g_dlg_text_phase = 1;
    if (aligned) {
      tmp_text_set_alpha(tmp, 1.0f);
      g_dlg_text_phase = 2;
      if (g_dlg_text_logs < 4) {
        rp_log(TAG, "dialogue text: typewriter centered pref=%.3f wrapped=%d axis=%.4f waited=%d",
               pref, wrapped, frame_x, g_dlg_text_hold_calls);
        ++g_dlg_text_logs;
      }
    } else {
      ++g_dlg_text_hold_calls;
      if (g_dlg_text_hold_calls > 90) {
        tmp_text_set_alpha(tmp, 1.0f);
        g_dlg_text_phase = 2;
        if (g_dlg_text_logs < 4) {
          rp_log(TAG, "dialogue text: metrics unavailable; restored after %d calls", g_dlg_text_hold_calls);
          ++g_dlg_text_logs;
        }
      } else {
        tmp_text_set_alpha(tmp, 0.0f);
      }
    }
  }

  // Keep the prompt camera on the fixed ornament axis and carry the speaker
  // name clone by the same world delta so its screen position stays put.
  if (fabsf(cam_delta) > 0.00005f) {
    cam_pos[0] = frame_x;
    moved_cam = transform_set_world_position(cam_t, cam_pos);
    if (moved_cam) {
      void *name = *(void **)((char *)self + HKD_DLG_NAME_CLONE);
      if (name) {
        float np[3] = {0};
        if (transform_world_position(name, np)) {
          np[0] += cam_delta;
          moved_name = transform_set_world_position(name, np);
        }
      }
    }
  }
  if (!g_dlg_frame_active) {
    g_dlg_frame_active = 1;
    rp_log(TAG, "dialogue frame anchored: axis=%.4f oldCameraX=%.4f pref=%.3f movedCamera=%d movedName=%d",
           frame_x, old_cam[0], pref, moved_cam, moved_name);
  }
}

static void hide_settings_overlay(void) {
  if (!g_vm) return;
  JNIEnv *env = NULL;
  int attached = 0;
  jint got = (*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6);
  if (got == JNI_EDETACHED) {
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK) {
      rp_log(TAG, "settings overlay: could not attach JNI thread");
      return;
    }
    attached = 1;
  } else if (got != JNI_OK || !env) {
    rp_log(TAG, "settings overlay: no JNIEnv (%d)", (int)got);
    return;
  }
  if (!g_settings_class) {
    rp_log(TAG, "settings overlay: Java class was never registered");
  } else {
    jmethodID fn = (*env)->GetStaticMethodID(env, g_settings_class, "hideLauncher", "()V");
    if (fn) (*env)->CallStaticVoidMethod(env, g_settings_class, fn);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: Java hideLauncher raised");
    } else if (fn) {
      rp_log(TAG, "settings overlay: hideLauncher requested");
    } else {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: hideLauncher method missing");
    }
  }
  if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

// r9: the Java overlay is INVISIBLE from Activity.onCreate until the first
// launcher OnGUI pass.  EnsureStyles is called at the top of HKBoot.OnGUI,
// before its labels and buttons are laid out, so request visibility there
// instead of letting the Android view cover Unity's splash / black screen.
static void show_settings_overlay(void) {
  if (!g_vm) return;
  JNIEnv *env = NULL;
  int attached = 0;
  jint got = (*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6);
  if (got == JNI_EDETACHED) {
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK) {
      rp_log(TAG, "settings overlay: could not attach JNI thread to show");
      return;
    }
    attached = 1;
  } else if (got != JNI_OK || !env) {
    rp_log(TAG, "settings overlay: no JNIEnv to show (%d)", (int)got);
    return;
  }
  if (!g_settings_class) {
    rp_log(TAG, "settings overlay: Java class was never registered before show");
  } else {
    jmethodID fn = (*env)->GetStaticMethodID(env, g_settings_class, "showLauncher", "()V");
    if (fn) (*env)->CallStaticVoidMethod(env, g_settings_class, fn);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: Java showLauncher raised");
    } else if (fn) {
      rp_log(TAG, "settings overlay: showLauncher requested at first launcher OnGUI");
    } else {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: showLauncher method missing");
    }
  }
  if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void on_enter(GumInvocationContext *ic, gpointer user_data) {
  (void)user_data;
  // user_data belongs to the listener; the per-attach id lives in
  // listener_function_data (GumAttachOptions.listener_function_data below).
  HookId id = (HookId)GPOINTER_TO_INT(GUM_IC_GET_FUNC_DATA(ic, gpointer));
  // on_leave is entered after the call; keep the this pointer seen on entry
  // instead of depending on the post-call argument snapshot.
  if (id == HOOK_HUD_LAYOUT)
    g_hud_diag_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_POLL_TOUCH)
    g_poll_diag_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_POLL_ITEM_TAP) {
    g_item_tap_self = gum_invocation_context_get_nth_argument(ic, 0);
    // il2cpp's ARM64 thiscall ABI passes this in x0 and the two floats in
    // s0/s1.  Gum exposes them as the low lanes of the vector register state.
    g_item_tap_nx = ic->cpu_context ? ic->cpu_context->v[0].s : -1.0f;
    g_item_tap_ny = ic->cpu_context ? ic->cpu_context->v[1].s : -1.0f;
  }
  if (id == HOOK_TAB_SLIDE)
    g_slide_diag_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_CENTER_DIALOGUE)
    g_dlg_diag_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_ANY_RENDERER) {
    // AnyRendererDrawing is an instance method: arg0 is HKDualScreen, arg1
    // is the tutorial Transform being inspected.
    g_gate_root = gum_invocation_context_get_nth_argument(ic, 1);
    ++g_gate_depth;
  }
  if (id == HOOK_EFFECTIVE_ALPHA)
    g_gate_renderer = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_FONT) {
    ensure_cjk_font();
    if (!g_settings_shown) {
      g_settings_shown = 1;
      show_settings_overlay();
    }
    return;
  }
  if (id == HOOK_TWEAK_REFRESH) { ++g_tweak_refresh_depth; return; }
  if (id == HOOK_START_GAME) {
    if (!g_settings_hidden_logged) {
      g_settings_hidden_logged = 1;
      rp_log(TAG, "StartGame: hiding pre-launch display settings button");
    }
    hide_settings_overlay();
    return;
  }
  if (id == HOOK_APPLY_CAMERA) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    void *cam = self ? *(void **)((char *)self + HKD_ATTR_CAMERA) : NULL;
    void *cam_t = component_transform(cam);
    if (cam_t && transform_world_position(cam_t, g_prev_camera_position))
      g_prev_camera_position_ok = 1;
    return;
  }
  if (id == HOOK_TAB_SLIDE) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    void *outgoing = self ? *(void **)((char *)self + HKD_SLIDE_OUT) : NULL;
    float *slide_t = self ? (float *)((char *)self + HKD_SLIDE_T) : NULL;
    unsigned char *valid = self ? (unsigned char *)((char *)self + HKD_SLIDE_CAM_VALID) : NULL;
    if (self && outgoing && slide_t && valid && *slide_t < 1.0f && !*valid &&
        g_prev_camera_position_ok) {
      // The upstream tab-change code accidentally placed both of these
      // assignments after '//' on the slideDir line, so they never ran.  The
      // outgoing clone was then placed at compRoot in the new camera framing
      // instead of starting from its on-screen position under the old camera.
      // Restore the intended capture. TabSlideTick will do the compensated
      // horizontal exit using this old camera position.
      float *start = (float *)((char *)self + HKD_SLIDE_START_CAM);
      start[0] = g_prev_camera_position[0];
      start[1] = g_prev_camera_position[1];
      start[2] = g_prev_camera_position[2];
      *valid = 1;
      int dir = *(int *)((char *)self + HKD_SLIDE_DIR);
      rp_log(TAG, "r8 slide: captured outgoing camera start (%.4f,%.4f,%.4f) dir=%d t=%.3f clone=%p",
             start[0], start[1], start[2], dir, *slide_t, outgoing);
    }
    return;
  }
  if (id == HOOK_TMP_TEXT) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    void *str = gum_invocation_context_get_nth_argument(ic, 1);
    char *utf8 = managed_to_utf8(str);
    if (!utf8) return;
    {
      char *oname = diagnostic_object_name(self);
      if (oname && strcmp(oname, "Text Name") == 0) g_seen_tmp_name = self;
      if (oname && strcmp(oname, "Text Desc") == 0) g_seen_tmp_desc = self;
      g_free(oname);
    }
    int in_tweaks = g_tweak_refresh_depth > 0;
    // r6 diagnostics: the area-title label is cloned from the game's TMP
    // template.  Record real in-game text assignments (originals only) so we
    // can identify that clone generically instead of matching one place name.
    if (!in_tweaks && utf8[0]) {
      static int logged_plain;
      if (logged_plain < 160) {
        ++logged_plain;
        char *object_name = diagnostic_object_name(self);
        rp_log(TAG, "plain TMP #%d self=%p object=%s bytes=%d text=%s", logged_plain,
               self, object_name ? object_name : "?", (int)strlen(utf8), utf8);
        g_free(object_name);
      }
    }
    void *zh = (in_tweaks || is_tweak_header(utf8)) ? tweak_translated_string(utf8) : NULL;
    // The HUD names its area-title clone F_AreaName (the original world
    // template has a different name). Use that identity so EVERY room title
    // gets repaired, not just one hard-coded place.
    if (!in_tweaks) {
      char *clone_name = diagnostic_object_name(self);
      if (clone_name && strcmp(clone_name, "F_AreaName") == 0) {
        g_area_title_tmp = self;
        repair_clipped_location(self, utf8);
      }
      g_free(clone_name);
    }
    if (zh) {
      gum_invocation_context_replace_nth_argument(ic, 1, zh);
      static int logged_tweaks;
      if (logged_tweaks < 200) {
        ++logged_tweaks;
        rp_log(TAG, "%s TMP text -> zh (%d)", in_tweaks ? "tweak" : "header", logged_tweaks);
      }
    } else if (in_tweaks && utf8[0]) {
      static int logged_misses;
      if (logged_misses < 8) {
        ++logged_misses;
        rp_log(TAG, "tweak TMP text not in table: %s", utf8);
      }
    }
    g_free(utf8);
    return;
  }
  if (id == HOOK_BOOT) {
    if (g_recovery_state) return;
    g_recovery_state = 1;
    void *app_class = find_class("UnityEngine", "Application");
    void *get_dir = app_class ? A.class_get_method(app_class, "get_persistentDataPath", 0) : NULL;
    if (!get_dir) { LOGW("save recovery: persistentDataPath unavailable"); return; }
    void *exc = NULL;
    void *s = A.runtime_invoke(get_dir, NULL, NULL, &exc);
    if (exc || !s) { log_exception("Application.get_persistentDataPath", exc); return; }
    char *dir = managed_to_utf8(s);
    if (!dir) return;
    // This is deterministic, identity-independent file I/O.  Do it once on
    // the managed UI thread immediately before HKBoot examines installed data.
    int n = hkrpduo_recover_saves(dir);
    LOGI("save recovery at %s: %d slot(s) restored", dir, n);
    g_free(dir);
    return;
  }
  void *text = gum_invocation_context_get_nth_argument(ic, 0);
  if (!text) return;
  // Do not dereference arbitrary first args of unrelated overloads.  We attach
  // only to the two string overloads identified by their exact RVAs.
  char *utf8 = managed_to_utf8(text);
  if (!utf8) return;
  // Never send CJK glyphs to a font that was not positively validated above.
  // If the original skin font could not be augmented, leave every string in
  // its original English form: the launcher stays completely readable.
  if (g_font_state != 1) { g_free(utf8); return; }
  void *zh = translated_string(utf8);
  if (zh) gum_invocation_context_replace_nth_argument(ic, 0, zh);
  g_free(utf8);
}

// The upstream Mod pane hit-tests only the tight TMP bounds of a row/button
// (plus roughly half a world unit).  The visible labels are narrow, and the
// gaps between columns/rows are consequently dead.  Keep the upstream
// selection and two-tap confirmation semantics intact, but make the entire
// row and each action button a comfortable target: remap a clean single tap
// to the centre of the real renderer.  The table is consumed in libhkgpu by
// HKAux.getCleanTapX/Y; drag/scroll coordinates are not affected.
// libhkgpu is loaded separately by HKAux.  Resolve its optional exports at
// runtime rather than leaving undefined symbols in this library (the Android
// linker does not allow an undefined symbol from a later plugin lookup).
typedef void (*hk_menu_reset_fn)(void);
typedef void (*hk_menu_add_fn)(float, float, float, float, float, float);
static hk_menu_reset_fn g_menu_reset;
static hk_menu_add_fn g_menu_add;
static void menu_touch_import(void) {
  static void *gpu;
  if (!g_menu_reset) {
    // Promote the already-loaded GPU plugin into the global group.  It is
    // opened by HKAux in a local group, so RTLD_DEFAULT alone cannot see it.
    if (!gpu) gpu = dlopen("libhkgpu.so", RTLD_NOW | RTLD_GLOBAL);
    if (!gpu) gpu = dlopen("libhkgpu.so", RTLD_NOW | RTLD_GLOBAL | RTLD_NOLOAD);
    if (gpu) g_menu_reset = (hk_menu_reset_fn)dlsym(gpu, "hkMenuTouchReset");
    if (gpu) g_menu_add = (hk_menu_add_fn)dlsym(gpu, "hkMenuTouchAdd");
  }
}
static int g_menu_touch_logged;
static void update_menu_touch_targets(void *self) {
  menu_touch_import();
  if (!self || !g_menu_reset || !g_menu_add) return;
  if (!*(unsigned char *)((char *)self + 0x734)) {
    g_menu_reset();
    g_menu_touch_logged = 0;
    return;
  }
  void *cam = *(void **)((char *)self + HKD_ATTR_CAMERA);
  float s = 0.0f, cp[3] = {0};
  if (!cam || !camera_orthographic_size(cam, &s) || s < 0.01f) { g_menu_reset(); return; }
  void *ct = component_transform(cam);
  if (!ct || !transform_world_position(ct, cp)) { g_menu_reset(); return; }
  // TweaksPaneTick sets aspect = BOTTOM_W/BOTTOM_H, orthographic = true,
  // rect = (0,0,1,1), and places the camera at the pane centre.  The GL blit
  // maps normalised viewport coordinates directly to the 1280x960 touch area.
  float halfW = s * (1240.0f / 1080.0f);
  g_menu_reset();
  int nlog = 0;
  // Action buttons are only visible/meaningful for a selected save-state row.
  int sel = *(int *)((char *)self + 0x7F4);
  if (sel >= 19 && sel <= 22) {
    const int offs[3] = {0x7D0, 0x7D8, 0x7E0};
    for (int i = 0; i < 3; ++i) {
      void *r = *(void **)((char *)self + offs[i]);
      float b[6];
      if (!r || !renderer_world_bounds(r, b)) continue;
      float nx = 0.5f + (b[0] - cp[0]) / (2.0f * halfW);
      float ny = 0.5f - (b[1] - cp[1]) / (2.0f * s);
      if (ny < 0.16f || ny > 0.84f) continue;
      // The three right-hand buttons form one full-width action column.  The
      // tap area is wide, while the value handed upstream is the actual TMP
      // centre inside its original hit box.
      g_menu_add(0.82f, ny, 0.20f, 0.034f, nx, ny);
      if (!g_menu_touch_logged) { nlog++; rp_log(TAG, "menu touch target action %d renderer=(%.4f,%.4f) -> norm=(%.4f,%.4f)", i, b[0], b[1], nx, ny); }
    }
  }
  void *list = *(void **)((char *)self + 0x788);
  if (list) {
    void *items = *(void **)((char *)list + 0x10);
    int n = *(int *)((char *)list + 0x18);
    if (items && n > 0 && n <= 40) {
      for (int i = 0; i < n; ++i) {
        char *it = (char *)items + 0x20 + i * 24;
        void *r = *(void **)(it + 8);
        int id = *(int *)(it + 16);
        float b[6];
        if (!r || id < 0 || !renderer_world_bounds(r, b)) continue;
        float nx = 0.5f + (b[0] - cp[0]) / (2.0f * halfW);
        float ny = 0.5f - (b[1] - cp[1]) / (2.0f * s);
        if (ny < 0.18f || ny > 0.84f) continue;
        // Whole left pane (labels and values).  The lookup rectangle covers
        // the pane, but the remapped point is the actual TMP centre so the
        // upstream Renderer.bounds hit-test is guaranteed to succeed.
        g_menu_add(0.32f, ny, 0.32f, 0.039f, nx, ny);
        if (!g_menu_touch_logged) { nlog++; rp_log(TAG, "menu touch target row id=%d renderer=(%.4f,%.4f) -> norm=(%.4f,%.4f)", id, b[0], b[1], nx, ny); }
      }
    }
  }
  if (!g_menu_touch_logged) {
    g_menu_touch_logged = 1;
    rp_log(TAG, "menu touch targets installed (camera=(%.3f,%.3f) ortho=%.3f)", cp[0], cp[1], s);
  }
}

// World-space bounds of a TMP object's actual text geometry.  Renderer.bounds
// on the bottom-screen clones is not a substitute for this: for these TMP
// objects it reports a zero-extent box at the transform pivot, which made the
// upstream layout code place details at the pivot instead of the glyphs.
static int tmp_tight_world_bounds(void *text, void *tr, float mn[3], float mx[3]) {
  float b[6] = {0};
  if (!text || !tr || !tmp_text_tight_bounds(text, b)) return 0;
  float lo[3] = { b[0] - b[3], b[1] - b[4], b[2] - b[5] };
  float hi[3] = { b[0] + b[3], b[1] + b[4], b[2] + b[5] };
  float a[3] = {0}, c[3] = {0};
  if (!transform_point(tr, lo, a) || !transform_point(tr, hi, c)) return 0;
  mn[0] = fminf(a[0], c[0]); mn[1] = fminf(a[1], c[1]); mn[2] = fminf(a[2], c[2]);
  mx[0] = fmaxf(a[0], c[0]); mx[1] = fmaxf(a[1], c[1]); mx[2] = fmaxf(a[2], c[2]);
  return 1;
}

// Bottom-screen TMP.Renderer.bounds reports a zero-extent box for the cloned
// charm details.  The upstream layout consequently anchors their transforms at
// the local pivot, far outside the screen.  Re-anchor the real glyph bounds
// (TMP.TextBounds transformed to world space) at the intended top-left, and
// apply the same original correction to the charm-cost pips container.
// This remains idempotent when upstream lays out the pane again.
static void *g_cfix_tn, *g_cfix_dt, *g_cfix_pips;
static int g_cfix_pip_charm, g_cfix_pip_count;
static float g_cfix_pip_targets[8][3];
static int g_cfix_valid;
static float g_cfix_name_left, g_cfix_name_top, g_cfix_desc_left, g_cfix_desc_top;
static float g_cfix_shift_x, g_cfix_shift_y;
static float g_cfix_last_np[3], g_cfix_last_dp[3], g_cfix_pip_base[3];

static void repair_bottom_details(void *self) {
  if (!self) return;
  int tab = *(int *)((char *)self + 0xA0);
  int sel_kind = *(int *)((char *)self + 0x630);

  if (tab == 2 && sel_kind == 1 && *(int *)((char *)self + 0x634) > 0) {
    void *nt = *(void **)((char *)self + 0x30);
    void *dt = *(void **)((char *)self + 0x38);
    void *pips = *(void **)((char *)self + 0x58);
    if (nt && dt && g_seen_tmp_name && g_seen_tmp_desc &&
        component_transform(g_seen_tmp_name) == nt &&
        component_transform(g_seen_tmp_desc) == dt) {
      float np[3] = {0}, dp[3] = {0}, nmin[3], nmax[3], dmin[3], dmax[3];
      if (transform_world_position(nt, np) && transform_world_position(dt, dp) &&
          tmp_tight_world_bounds(g_seen_tmp_name, nt, nmin, nmax) &&
          tmp_tight_world_bounds(g_seen_tmp_desc, dt, dmin, dmax)) {
        int applied = g_cfix_valid && g_cfix_tn == nt && g_cfix_dt == dt &&
          fabsf(np[0] - g_cfix_last_np[0]) < 0.002f &&
          fabsf(np[1] - g_cfix_last_np[1]) < 0.002f &&
          fabsf(dp[0] - g_cfix_last_dp[0]) < 0.002f &&
          fabsf(dp[1] - g_cfix_last_dp[1]) < 0.002f;
        if (!applied) {
          g_cfix_tn = nt; g_cfix_dt = dt;
          g_cfix_name_left = np[0]; g_cfix_name_top = np[1];
          g_cfix_desc_left = dp[0]; g_cfix_desc_top = dp[1];
          g_cfix_shift_x = g_cfix_name_left - nmin[0];
          g_cfix_shift_y = g_cfix_name_top - nmax[1];
        }
        float ndx = g_cfix_name_left - nmin[0];
        float ndy = g_cfix_name_top - nmax[1];
        float ddx = g_cfix_desc_left - dmin[0];
        float ddy = g_cfix_desc_top - dmax[1];
        float nnew[3] = { np[0] + ndx, np[1] + ndy, np[2] };
        float dnew[3] = { dp[0] + ddx, dp[1] + ddy, dp[2] };
        transform_set_world_position(nt, nnew);
        transform_set_world_position(dt, dnew);
        memcpy(g_cfix_last_np, nnew, sizeof(nnew));
        memcpy(g_cfix_last_dp, dnew, sizeof(dnew));
        g_cfix_valid = 1;
        if (pips) {
          float pp[3] = {0};
          if (transform_world_position(pips, pp)) {
            const int charm_id = *(int *)((char *)self + 0x634);
            if (g_cfix_pips != pips) {
              g_cfix_pips = pips;
              memcpy(g_cfix_pip_base, pp, sizeof(pp));
              g_cfix_pip_charm = -1;
            }
            float ptarget[3] = { g_cfix_pip_base[0] + g_cfix_shift_x,
                                 g_cfix_pip_base[1] + g_cfix_shift_y,
                                 g_cfix_pip_base[2] };
            const int new_selection = g_cfix_pip_charm != charm_id || g_cfix_pip_count == 0;
            if (new_selection) {
              g_cfix_pip_count = transform_child_count(pips);
              if (g_cfix_pip_count < 0) g_cfix_pip_count = 0;
              if (g_cfix_pip_count > 8) g_cfix_pip_count = 8;
              // Upstream laid these children out against the uncorrected name.
              // The whole-container shift is the correction it missed; apply
              // that to every child's own world position as well.
              for (int i = 0; i < g_cfix_pip_count; ++i) {
                memset(g_cfix_pip_targets[i], 0, sizeof(g_cfix_pip_targets[i]));
                void *pt = transform_get_child(pips, i);
                if (pt && transform_world_position(pt, g_cfix_pip_targets[i])) {
                  g_cfix_pip_targets[i][0] += g_cfix_shift_x;
                  g_cfix_pip_targets[i][1] += g_cfix_shift_y;
                }
              }
              g_cfix_pip_charm = charm_id;
            }
            transform_set_world_position(pips, ptarget);
            // LayoutCharmsRedesign cached its inline positions before our glyph
            // correction. Its second pass can therefore put the pips back at
            // the old, off-screen name bounds. Re-assert each child's world
            // position from the first, correctly-laid-out frame of this charm.
            for (int i = 0; i < g_cfix_pip_count; ++i) {
              void *pt = transform_get_child(pips, i);
              if (pt && g_cfix_pip_targets[i][0] != 0.0f)
                transform_set_world_position(pt, g_cfix_pip_targets[i]);
            }
          }
        }
      }
    }
    return;
  }
  g_cfix_valid = 0;
  g_cfix_tn = g_cfix_dt = NULL;
  g_cfix_pip_charm = -1;
  g_cfix_pip_count = 0;

  // The upstream inventory control prompt used zero-extent Renderer bounds
  // for the TMP name.  Keep its glyph and verb placement, but move the
  // description below their real rendered bottom when they would overlap.
  if (tab == 1 && sel_kind == 0 &&
      *(unsigned char *)((char *)self + 0x6B0) &&
      *(unsigned char *)((char *)self + 0x6A8)) {
    void *tdt = *(void **)((char *)self + 0x688);
    void *glyph = *(void **)((char *)self + 0x648);
    void *cfgobj = *(void **)((char *)self + 0x870);
    if (tdt && glyph && cfgobj && g_seen_tmp_desc &&
        component_transform(g_seen_tmp_desc) == tdt) {
      float dp[3] = {0}, dmin[3], dmax[3], gb[6] = {0};
      if (transform_world_position(tdt, dp) &&
          tmp_tight_world_bounds(g_seen_tmp_desc, tdt, dmin, dmax) &&
          renderer_world_bounds(glyph, gb)) {
        float gap = ((float *)cfgobj)[0x1EC / 4];
        float desired_top = gb[1] - gb[4] - gap;
        if (dmax[1] > desired_top + 0.002f) {
          float dnew[3] = { dp[0], dp[1] + desired_top - dmax[1], dp[2] };
          transform_set_world_position(tdt, dnew);
        }
      }
    }
  }
}

// The equipped-charm row is deliberately drawn on frameRoot on every tab, so
// PollItemTap does not see it when it scans paneClone for charm backboards.
// The renderers are kept in ascending charm-number order by
// UpdateEquipCharmRow.  Map the tapped row slot back to that number through
// PlayerData.equippedCharms and reuse the normal charm-detail population path.
static int equipped_charm_id_for_row(int row) {
  static void *get_instance_fn;
  if (row < 0 || row >= 40) return 0;
  if (!get_instance_fn) {
    void *pd_class = find_class("", "PlayerData");
    if (pd_class) get_instance_fn = A.class_get_method(pd_class, "get_instance", 0);
  }
  if (!get_instance_fn) return 0;
  void *exc = NULL;
  void *pd = A.runtime_invoke(get_instance_fn, NULL, NULL, &exc);
  if (exc || !pd) return 0;
  void *list = *(void **)((char *)pd + 0x3D0); // List<int> equippedCharms
  if (!list) return 0;
  void *arr = *(void **)((char *)list + 0x10);
  int count = *(int *)((char *)list + 0x18);
  if (!arr || count <= 0 || count > 40) return 0;
  int ids[40];
  const int base = (int)A.array_header_size();
  for (int i = 0; i < count; ++i) ids[i] = *(int *)((char *)arr + base + i * 4);
  // The sprite row is populated with ascending ids, not equip order.
  for (int i = 1; i < count; ++i) {
    int v = ids[i], j = i - 1;
    while (j >= 0 && ids[j] > v) { ids[j + 1] = ids[j]; --j; }
    ids[j + 1] = v;
  }
  return row < count ? ids[row] : 0;
}

static void accept_equipped_icon_tap(void *self, float nx, float ny) {
  if (!self || nx < 0.0f || nx > 1.0f || ny < 0.0f || ny > 1.0f) return;
  if (*(int *)((char *)self + 0xA0) != 2) return; // only the Charms tab
  int row_count = *(int *)((char *)self + 0x2E4);
  void *list = *(void **)((char *)self + 0x2D8); // List<SpriteRenderer>
  void *cam = *(void **)((char *)self + HKD_ATTR_CAMERA);
  if (row_count <= 0 || row_count > 11 || !list || !cam) return;
  void *arr = *(void **)((char *)list + 0x10);
  int count = *(int *)((char *)list + 0x18);
  if (!arr || count < row_count) return;
  float cp[3] = {0}, s = 0.0f, asp = 0.0f;
  if (!transform_world_position(component_transform(cam), cp) ||
      !camera_orthographic_size(cam, &s) || s <= 0.01f ||
      !camera_aspect(cam, &asp) || asp <= 0.01f) return;
  float halfH = s, halfW = s * asp;
  float wx = cp[0] + (nx - 0.5f) * 2.0f * halfW;
  float wy = cp[1] + (0.5f - ny) * 2.0f * halfH;
  const int base = (int)A.array_header_size();
  int match = -1;
  float best = 1e30f;
  for (int i = 0; i < row_count; ++i) {
    void *sr = *(void **)((char *)arr + base + i * 8);
    float b[6] = {0};
    if (!sr || !renderer_world_bounds(sr, b)) continue;
    // A small world-space margin makes the small top-strip icons comfortable
    // to tap without reaching the title or the tab band.
    float pad = fmaxf(0.022f * s, 0.04f);
    float dx = wx - b[0], dy = wy - b[1];
    if (fabsf(dx) > b[3] + pad || fabsf(dy) > b[4] + pad) continue;
    float dist = dx * dx + dy * dy;
    if (dist < best) { best = dist; match = i; }
  }
  if (match < 0) return;
  int charm_id = equipped_charm_id_for_row(match);
  if (charm_id <= 0) return;
  void *pane = *(void **)((char *)self + 0x78);
  if (!pane) return;
  // Use the real equipped-row SpriteRenderer's transform for the selection
  // cursor.  The normal charm detail path will display that icon at top-right.
  void *sr = *(void **)((char *)arr + base + match * 8);
  void *tr = component_transform(sr);
  if (!tr) return;
  *(void **)((char *)self + 0x628) = tr;
  *(int *)((char *)self + 0x630) = 1;
  *(int *)((char *)self + 0x634) = charm_id;
  *(void **)((char *)self + 0x638) = NULL;
  static void *populate_fn;
  if (!populate_fn) {
    void *klass = find_class("", "HKDualScreen");
    if (klass) populate_fn = A.class_get_method(klass, "PopulateCharmDetail", 1);
  }
  if (!populate_fn) return;
  void *args[1] = { pane };
  void *exc = NULL;
  A.runtime_invoke(populate_fn, self, args, &exc);
  if (exc) { rp_log(TAG, "equipped charm detail invoke raised"); return; }
  repair_bottom_details(self);
  rp_log(TAG, "equipped charm icon tapped: row=%d charm=%d nx=%.4f ny=%.4f", match, charm_id, nx, ny);
}

static void on_leave(GumInvocationContext *ic, gpointer user_data) {
  (void)user_data;
  HookId id = (HookId)GPOINTER_TO_INT(GUM_IC_GET_FUNC_DATA(ic, gpointer));
  if (id == HOOK_TWEAK_REFRESH && g_tweak_refresh_depth > 0) --g_tweak_refresh_depth;
  if (id == HOOK_ANY_RENDERER) {
    if (g_gate_depth > 0) --g_gate_depth;
    return;
  }
  if (id == HOOK_EFFECTIVE_ALPHA) {
    if (g_gate_depth > 0 && g_gate_root && g_gate_renderer) {
      // Focus_prompt_temp has a helper particle renderer named "New Game
      // Object" whose alpha stays 1 after the prompt, icon, and label have
      // faded to zero. Upstream's alpha gate then treats the finished
      // tutorial as drawing forever, hides both companion cameras, and
      // leaves the lower screen black until a scene change rebuilds the HUD.
      // While the tutorial root is being evaluated, exclude that residual
      // renderer from the effective-alpha test. The actual displayed parts
      // still fade normally (threshold 0.08), so the prompt appears while it
      // is shown and the HUD returns as soon as it has faded.
      GumArm64CpuContext *cpu = (GumArm64CpuContext *)ic->cpu_context;
      if (cpu) {
        char *root_name = diagnostic_object_name(g_gate_root);
        if (root_name && strcmp(root_name, "Focus_prompt_temp") == 0) {
          char *renderer_name = diagnostic_object_name(g_gate_renderer);
          if (renderer_name && strcmp(renderer_name, "New Game Object") == 0) {
            cpu->v[0].s = 0.0f;
            if (g_gate_fix_logs < 4) {
              ++g_gate_fix_logs;
              rp_log(TAG, "tutorial fade gate: ignored residual renderer after prompt fade");
            }
          }
          g_free(renderer_name);
        }
        g_free(root_name);
      }
    }
    return;
  }
  if (id == HOOK_CENTER_DIALOGUE) {
    // CenterDialogue has just placed the bottom-screen speaker-name clone.
    // Its source card has an opening slide, and for one frame an empty TMP
    // bounds fallback makes the clone shrink to its 30% floor and dip towards
    // the middle.  Those samples cannot be repaired by a little smoothing:
    // any visible intermediate frame is the jump the user sees.  Gate only
    // the renderers and reveal the unmodified finished layout once it settles.
    void *self = g_dlg_diag_self;
    if (!self) return;
    stabilize_dialogue_frame(self);
    void *clone = *(void **)((char *)self + HKD_DLG_NAME_CLONE);
    int routed = *(unsigned char *)((char *)self + HKD_DLG_NAME_ROUTED);
    if (!routed || !clone) {
      g_dlg_name_phase = 0;
      g_dlg_name_seen_clone = NULL;
      g_dlg_name_stable = 0;
      g_dlg_name_prev_valid = 0;
      return;
    }
    if (g_dlg_name_seen_clone != clone) {
      g_dlg_name_phase = 0;
      g_dlg_name_seen_clone = clone;
      g_dlg_name_stable = 0;
      g_dlg_name_prev_valid = 0;
    }
    if (g_dlg_name_phase == 2) return;
    g_dlg_name_phase = 1;
    void *cam = *(void **)((char *)self + HKD_PROMPT_CAMERA);
    static void *g_clone_local;
    float cl[3] = {0}, cp[3] = {0}, camp[3] = {0}, s = 0.0f;
    int gl = transform_vec3_get(clone, "get_localScale", &g_clone_local, cl);
    int gcp = transform_world_position(clone, cp);
    int gs = camera_orthographic_size(cam, &s);
    int gcamp = transform_world_position(component_transform(cam), camp);
    if (gl && gcp && gs && gcamp && s > 0.01f) {
      float sx = (cp[0] - camp[0]) / (s * 1280.0f / 960.0f) * 640.0f + 640.0f;
      float sy = (camp[1] + s - cp[1]) / (2.0f * s) * 960.0f;
      if (g_dlg_name_prev_valid &&
          fabsf(sx - g_dlg_name_prev_screen[0]) < 0.12f &&
          fabsf(sy - g_dlg_name_prev_screen[1]) < 0.12f &&
          fabsf(cl[0] - g_dlg_name_prev_scale) < 0.0001f) {
        ++g_dlg_name_stable;
      } else {
        g_dlg_name_stable = 0;
      }
      g_dlg_name_prev_screen[0] = sx;
      g_dlg_name_prev_screen[1] = sy;
      g_dlg_name_prev_scale = cl[0];
      g_dlg_name_prev_valid = 1;
      if (g_dlg_name_stable >= 2) {
        g_dlg_name_phase = 2;
        // Restore the text alpha in the release frame. Renderers and their
        // bounds stayed enabled throughout, so the settled layout is the
        // original final top-left one (not a geometry perturbed by hiding).
        void *tm = *(void **)((char *)self + HKD_DLG_NAME_TMPS);
        if (tm) {
          int n = *(int *)((char *)tm + 0x18);
          if (n > 8) n = 8;
          void **items = (void **)((char *)tm + 0x20);
          for (int i = 0; i < n; ++i)
            if (items[i]) tmp_text_set_alpha(items[i], 1.0f);
        }
        if (g_dlg_name_gate_logs < 12) {
          ++g_dlg_name_gate_logs;
          rp_log(TAG, "speaker name gate: revealed at settled top-left screen=(%.1f,%.1f) scale=%.4f", sx, sy, cl[0]);
        }
        return;
      }
    } else {
      g_dlg_name_stable = 0;
      g_dlg_name_prev_valid = 0;
    }
    // Hide only the clone's three TMP parts. Keep their Renderers enabled so
    // CenterDialogue continues to measure and place the real final geometry.
    void *tm = *(void **)((char *)self + HKD_DLG_NAME_TMPS);
    if (tm) {
      int n = *(int *)((char *)tm + 0x18);
      if (n > 8) n = 8;
      void **items = (void **)((char *)tm + 0x20);
      for (int i = 0; i < n; ++i)
        if (items[i]) tmp_text_set_alpha(items[i], 0.0f);
    }
    return;
  }
  if (id == HOOK_TAB_SLIDE && g_slide_diag_samples < 90) {
    void *self = g_slide_diag_self;
    void *outgoing = self ? *(void **)((char *)self + HKD_SLIDE_OUT) : NULL;
    float slide_t = self ? *(float *)((char *)self + HKD_SLIDE_T) : 1.0f;
    unsigned char valid = self ? *(unsigned char *)((char *)self + HKD_SLIDE_CAM_VALID) : 0;
    if (self && outgoing && slide_t < 1.0f && valid) {
      float out_pos[3] = {0}, cam_pos[3] = {0};
      void *out_t = gameobject_transform(outgoing);
      int got_out = transform_world_position(out_t, out_pos);
      void *cam = *(void **)((char *)self + HKD_ATTR_CAMERA);
      int got_cam = transform_world_position(component_transform(cam), cam_pos);
      ++g_slide_diag_samples;
      rp_log(TAG, "r8 slide #%d t=%.3f dir=%d valid=%d oldCam=(%.3f,%.3f) newCam=(%.3f,%.3f) outgoingWorld=(%.3f,%.3f) got=%d,%d",
             g_slide_diag_samples, slide_t, *(int *)((char *)self + HKD_SLIDE_DIR),
             (int)valid, g_prev_camera_position[0], g_prev_camera_position[1],
             cam_pos[0], cam_pos[1], out_pos[0], out_pos[1], got_cam, got_out);
    }
  }
  if (id == HOOK_HUD_LAYOUT && g_gear_probe_logs < 12) {
    void *self = g_hud_diag_self;
    void *cam = self ? *(void **)((char *)self + HKD_ATTR_CAMERA) : NULL;
    float s = -1.0f;
    int got_s = camera_orthographic_size(cam, &s);
    void *gear = self ? *(void **)((char *)self + HKD_GEAR_TRANSFORM) : NULL;
    void *fps_r = self ? *(void **)((char *)self + HKD_STATS_RENDERER) : NULL;
    float gp[3] = {0}, b[6] = {0};
    int got_g = transform_world_position(gear, gp);
    int got_b = renderer_world_bounds(fps_r, b);
    if (gear || got_g || got_b || got_s) {
      ++g_gear_probe_logs;
      rp_log(TAG, "r8 probe #%d self=%p cam=%p got_s=%d s=%.4f gear=%p got_g=%d gp=(%.3f,%.3f) fpsR=%p got_b=%d b=(%.3f,%.3f,%.3f,%.3f,%.3f,%.3f) rawOk=%d rawH=%.4f rawHalf=%.4f",
             g_gear_probe_logs, self, cam, got_s, s, gear, got_g, gp[0], gp[1], fps_r, got_b,
             b[0], b[1], b[2], b[3], b[4], b[5],
             self ? (int)*(unsigned char *)((char *)self + HKD_GEAR_ANCHOR_OK) : -1,
             self ? *(float *)((char *)self + HKD_GEAR_HEIGHT) : -1.0f,
             self ? *(float *)((char *)self + HKD_FPS_HALF_MAX) : -1.0f);
    }
  }
  if (id == HOOK_HUD_LAYOUT && g_gear_diag_logs < 220) {
    void *self = g_hud_diag_self;
    void *cam = self ? *(void **)((char *)self + HKD_ATTR_CAMERA) : NULL;
    float s = 0.0f;
    if (self && camera_orthographic_size(cam, &s) && s > 0.01f) {
      void *gear = *(void **)((char *)self + HKD_GEAR_TRANSFORM);
      void *fps_r = *(void **)((char *)self + HKD_STATS_RENDERER);
      float gp[3] = {0}, b[6] = {0};
      int got_g = transform_world_position(gear, gp);
      int got_b = renderer_world_bounds(fps_r, b);
      if (got_g && got_b) {
        float halfmax = *(float *)((char *)self + HKD_FPS_HALF_MAX);
        float gh = *(float *)((char *)self + HKD_GEAR_HEIGHT);
        int open = *(unsigned char *)((char *)self + HKD_TWEAKS_OPEN) ? 1 : 0;
        void *fr = *(void **)((char *)self + HKD_FRAME_ROOT);
        int changed = (fr != g_gear_last_frame_root) ||
                      fabsf(s - g_gear_last_s) > 0.0008f ||
                      fabsf(gp[0] - g_gear_last_x) > 0.01f ||
                      fabsf(gp[1] - g_gear_last_y) > 0.01f ||
                      fabsf(halfmax - g_gear_last_half) > 0.0003f ||
                      open != g_gear_last_open;
        if (changed) {
          ++g_gear_diag_logs;
          g_gear_last_frame_root = fr; g_gear_last_s = s;
          g_gear_last_x = gp[0]; g_gear_last_y = gp[1];
          g_gear_last_half = halfmax; g_gear_last_open = open;
          rp_log(TAG, "r8 gear #%d s=%.4f frameRef=%.4f halfMax=%.4f fps(minx=%.4f ext=%.4f cx=%.4f cy=%.4f sizeY=%.4f) gear=(%.4f,%.4f) gearH=%.4f open=%d",
                 g_gear_diag_logs, s, *(float *)((char *)self + 0x120),
                 halfmax, b[0] - b[3], b[3], b[0], b[1], b[4],
                 gp[0], gp[1], gh, open);
        }
      }
    }
  }
  if (id == HOOK_HUD_LAYOUT) {
    // r8: keep the settings gear in the SAME screen position on every tab.
    // Upstream keeps a world-space maximum of the FPS label half-width while
    // each tab's orthographic size (s) changes. That makes the horizontal
    // anchor depend on which tabs were visited. Its vertical gap also adds a
    // fixed world-space 0.55f to a size-proportional offset. Re-anchor using
    // the live (already scaled) FPS bounds center: x is stable for a given
    // layout, and a gap proportional to s stays fixed in screen pixels.
    void *self = g_hud_diag_self;
    void *gear = self ? *(void **)((char *)self + HKD_GEAR_TRANSFORM) : NULL;
    void *fps_r = self ? *(void **)((char *)self + HKD_STATS_RENDERER) : NULL;
    if (gear && fps_r && *(unsigned char *)((char *)self + HKD_GEAR_ANCHOR_OK)) {
      float s = 0.0f, p[3], b[6];
      void *cam = *(void **)((char *)self + HKD_ATTR_CAMERA);
      if (camera_orthographic_size(cam, &s) && s > 0.1f &&
          transform_world_position(gear, p) &&
          renderer_world_bounds(fps_r, b)) {
        float old_x = p[0], old_y = p[1];
        float target_x = b[0];
        float target_y = b[1] + 0.1556f * s;
        // Reject nonsensical results if a scene/camera is being rebuilt.
        if (fabsf(target_x - old_x) < 5.0f && fabsf(target_y - old_y) < 5.0f) {
          p[0] = target_x;
          p[1] = target_y;
          if (transform_set_world_position(gear, p) && g_gear_fix_logs < 20 &&
              (fabsf(target_x - old_x) > 0.005f || fabsf(target_y - old_y) > 0.005f)) {
            ++g_gear_fix_logs;
            rp_log(TAG, "r8 gear re-anchored #%d s=%.4f old=(%.4f,%.4f) new=(%.4f,%.4f) shift=(%.2f,%.2f)px",
                   g_gear_fix_logs, s, old_x, old_y, target_x, target_y,
                   (target_x - old_x) * 480.0f / s, (target_y - old_y) * 480.0f / s);
          }
        }
      }
    }
  }
  if (id == HOOK_HUD_LAYOUT) update_menu_touch_targets(g_hud_diag_self);
  if (id == HOOK_HUD_LAYOUT && g_area_title_tmp) {
    // Runs immediately after HKDualScreen.PositionHudStrip. That method
    // sets the title's centre at the right margin because its cached
    // Renderer is null. Measure the real TMP bounds and restore the intended
    // right anchor. This keeps the complete title inside the bottom screen
    // for every zone name and every chosen output aspect ratio.
    static void *bounds_fn, *scale_fn, *pos_fn, *setpos_fn;
    if (!bounds_fn) {
      void *temps = find_class("TMProOld", "TMP_Text");
      void *trans = find_class("UnityEngine", "Transform");
      if (temps) bounds_fn = A.class_get_method(temps, "get_bounds", 0);
      if (trans) {
        scale_fn = A.class_get_method(trans, "get_localScale", 0);
        pos_fn = A.class_get_method(trans, "get_localPosition", 0);
        setpos_fn = A.class_get_method(trans, "set_localPosition", 1);
      }
    }
    void *tr = *(void **)((char *)g_area_title_tmp + 0x2E0);
    if (!tr || !bounds_fn || !scale_fn || !pos_fn || !setpos_fn) return;
    void *exc = NULL;
    void *bv = A.runtime_invoke(bounds_fn, g_area_title_tmp, NULL, &exc);
    if (exc || !bv) return;
    float b[6]; memcpy(b, (char *)bv + 16, sizeof(b));
    exc = NULL;
    void *sv = A.runtime_invoke(scale_fn, tr, NULL, &exc);
    if (exc || !sv) return;
    float sc[3]; memcpy(sc, (char *)sv + 16, sizeof(sc));
    exc = NULL;
    void *pv = A.runtime_invoke(pos_fn, tr, NULL, &exc);
    if (exc || !pv) return;
    float pos[3]; memcpy(pos, (char *)pv + 16, sizeof(pos));
    // Bounds are in TMP-local coordinates; the transform scale maps them to
    // attrCam space. A small safety gap keeps antialias fringes on-screen.
    float right_extent = (b[0] + b[3]) * sc[0];
    if (!(right_extent > 0.0f) || right_extent > 5.0f) return;
    float old_x = pos[0];
    pos[0] = old_x - right_extent - 0.10f;
    void *args[1] = { pos };
    exc = NULL;
    A.runtime_invoke(setpos_fn, tr, args, &exc);
    static float last_extent = -1.0f;
    if (fabsf(last_extent - right_extent) > 0.01f) {
      last_extent = right_extent;
      rp_log(TAG, "area title right-aligned: measuredRightExtent=%.4f oldX=%.4f newX=%.4f scale=%.4f boundsW=%.4f",
             right_extent, old_x, pos[0], sc[0], b[3] * 2.0f);
    }
  }
  if (id == HOOK_HUD_LAYOUT) {
    void *self = g_hud_diag_self;
    void *cam = self ? *(void **)((char *)self + HKD_ATTR_CAMERA) : NULL;
    float cp[3] = {0}, ortho = 0.0f;
    if (self && transform_world_position(component_transform(cam), cp) &&
        camera_orthographic_size(cam, &ortho) && ortho > 0.01f) {
      repair_bottom_details(self);
    }
  }
  if (id == HOOK_POLL_TOUCH && g_poll_diag_self) {
    // PositionHudStrip runs before PollTouch in Tick.  Selecting a charm
    // re-runs the upstream layout from PollTouch; repair immediately so the
    // reset-to-pivot intermediate state is never presented on the aux screen.
    repair_bottom_details(g_poll_diag_self);
  }
  if (id == HOOK_POLL_ITEM_TAP && g_item_tap_self)
    accept_equipped_icon_tap(g_item_tap_self, g_item_tap_nx, g_item_tap_ny);
}

static int load_api(void) {
  A.handle = dlopen("libil2cpp.so", RTLD_NOW | RTLD_GLOBAL);
  if (!A.handle) { rp_log(TAG, "dlopen libil2cpp.so failed: %s", dlerror()); return 0; }
  int good = 1;
#define LOAD(name, symbol) do { \
      A.name = (name##_t)dlsym(A.handle, symbol); \
      if (!A.name) { rp_log(TAG, "missing IL2CPP export %s", symbol); good = 0; } \
    } while (0)
  LOAD(domain_get, "il2cpp_domain_get");
  LOAD(domain_get_assemblies, "il2cpp_domain_get_assemblies");
  LOAD(assembly_get_image, "il2cpp_assembly_get_image");
  LOAD(class_from_name, "il2cpp_class_from_name");
  // v1 looked up the non-existent il2cpp_class_get_method and
  // il2cpp_array_header_size, so initialisation always exited here.  These
  // are the real exported names in libil2cpp.so 1.0.3 (also used below).
  LOAD(class_get_method, "il2cpp_class_get_method_from_name");
  LOAD(object_new, "il2cpp_object_new");
  LOAD(string_new, "il2cpp_string_new");
  LOAD(array_new, "il2cpp_array_new");
  LOAD(array_header_size, "il2cpp_array_object_header_size");
  LOAD(runtime_invoke, "il2cpp_runtime_invoke");
  LOAD(gchandle_new, "il2cpp_gchandle_new");
  LOAD(runtime_class_init, "il2cpp_runtime_class_init");
  LOAD(format_exception, "il2cpp_format_exception");
#undef LOAD
  return good;
}

static const char *hook_debug_name(HookId id) {
  switch (id) {
    case HOOK_LABEL: return "GUILayout.Label(string)";
    case HOOK_BUTTON: return "GUILayout.Button(string)";
    case HOOK_FONT: return "HKBoot.EnsureStyles";
    case HOOK_BOOT: return "HKBoot.Boot";
    case HOOK_START_GAME: return "HKBoot.StartGame";
    case HOOK_TMP_TEXT: return "TMProOld.TMP_Text.set_text";
    case HOOK_TWEAK_REFRESH: return "HKDualScreen.RefreshTweaksPane";
    case HOOK_HUD_LAYOUT: return "HKDualScreen.PositionHudStrip";
    case HOOK_APPLY_CAMERA: return "HKDualScreen.ApplyCompanionCamera";
    case HOOK_TAB_SLIDE: return "HKDualScreen.TabSlideTick";
    case HOOK_ANY_RENDERER: return "HKDualScreen.AnyRendererDrawing";
    case HOOK_EFFECTIVE_ALPHA: return "HKDualScreen.EffectiveAlpha";
    case HOOK_CENTER_DIALOGUE: return "HKDualScreen.CenterDialogue";
    case HOOK_POLL_TOUCH: return "HKDualScreen.PollTouch";
    case HOOK_POLL_ITEM_TAP: return "HKDualScreen.PollItemTap";
    default: return "unknown hook";
  }
}

static void attach_hook(GumInterceptor *interceptor, GumInvocationListener *listener,
                        uintptr_t addr, HookId id) {
  if (!addr) return;
  GumAttachOptions options = {0};
  options.listener_function_data = GINT_TO_POINTER((int)id);
  GumAttachReturn r = gum_interceptor_attach(interceptor, GSIZE_TO_POINTER(addr),
                                            listener, &options);
  if (r != GUM_ATTACH_OK)
    rp_log(TAG, "gum attach failed for %s: %d", hook_debug_name(id), (int)r);
  else
    rp_log(TAG, "hook installed: %s at %p", hook_debug_name(id), (void *)addr);
}

static gpointer init_thread(gpointer unused) {
  (void)unused;
  // Activity.onCreate loads us, then UnityPlayer initialises libil2cpp.  Wait
  // for that library before asking the dynamic linker for its exports.
  rp_log(TAG, "agent thread started; waiting for libil2cpp.so");
  for (int i = 0; i < 600; ++i) {
    void *handle = dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
    if (handle) { dlclose(handle); break; }
    usleep(50000);
  }
  if (!load_api()) { rp_log(TAG, "FATAL: could not resolve IL2CPP API; launcher remains in English"); return NULL; }
  Dl_info info;
  void *anchor = dlsym(A.handle, "il2cpp_domain_get");
  if (!anchor || !dladdr(anchor, &info) || !info.dli_fbase) {
    LOGW("could not determine libil2cpp base"); return NULL;
  }
  uintptr_t base = (uintptr_t)info.dli_fbase;
  g_lib_base = base;
  rp_log(TAG, "libil2cpp base=%p; translations=%u", (void *)base,
         (unsigned)N_TRANSLATIONS);
  g_interceptor = gum_interceptor_obtain();
  GumInvocationListener *listener = gum_make_call_listener(on_enter, on_leave, NULL, NULL);
  gum_interceptor_begin_transaction(g_interceptor);
  attach_hook(g_interceptor, listener, base + RVA_ENSURE_STYLES, HOOK_FONT);
  attach_hook(g_interceptor, listener, base + RVA_BOOT, HOOK_BOOT);
  attach_hook(g_interceptor, listener, base + RVA_START_GAME, HOOK_START_GAME);
  attach_hook(g_interceptor, listener, base + RVA_LABEL_STRING, HOOK_LABEL);
  attach_hook(g_interceptor, listener, base + RVA_BUTTON_STRING, HOOK_BUTTON);
  attach_hook(g_interceptor, listener, base + RVA_TMP_OLD_SET_TEXT, HOOK_TMP_TEXT);
  attach_hook(g_interceptor, listener, base + RVA_TWEAK_REFRESH, HOOK_TWEAK_REFRESH);
  attach_hook(g_interceptor, listener, base + 0x01AF2748ULL, HOOK_HUD_LAYOUT);
  attach_hook(g_interceptor, listener, base + RVA_APPLY_COMPANION_CAMERA, HOOK_APPLY_CAMERA);
  attach_hook(g_interceptor, listener, base + RVA_TAB_SLIDE_TICK, HOOK_TAB_SLIDE);
  attach_hook(g_interceptor, listener, base + 0x01B05A74ULL, HOOK_ANY_RENDERER);
  attach_hook(g_interceptor, listener, base + 0x01B05CB4ULL, HOOK_EFFECTIVE_ALPHA);
  attach_hook(g_interceptor, listener, base + 0x01B039E8ULL, HOOK_CENTER_DIALOGUE);
  attach_hook(g_interceptor, listener, base + 0x01B1AEECULL, HOOK_POLL_TOUCH);
  attach_hook(g_interceptor, listener, base + 0x01B1B7F8ULL, HOOK_POLL_ITEM_TAP);
  gum_interceptor_end_transaction(g_interceptor);
  rp_log(TAG, "agent hooks committed (v1.0.5: equipped charm detail tapping)");
  return NULL;
}

__attribute__((constructor)) static void early_init(void) {
  rp_log(TAG, "libhkrpduo loaded (v1.0.5)");
  gum_init_embedded();
  pthread_t thread;
  if (pthread_create(&thread, NULL, init_thread, NULL) == 0) pthread_detach(thread);
  else rp_log(TAG, "FATAL: could not start patch initialisation thread");
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)reserved;
  g_vm = vm;
  return JNI_VERSION_1_6;
}
