// HK: Dual Souls — 汉化双屏增强版 v1.2.4.
// Thin orchestrator: platform hooks, lifecycle and calls into focused modules.
// Pinned to the official ARM64 1.0.3 binary.  No original game files are changed.
#include <jni.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "frida-gum.h"
#include "save_recovery.h"
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "zh_l10n.h"
#include "dialogue_fix.h"
#include "charm_item_fix.h"
#include "menu_touch.h"
#include "hud_tutorial_fix.h"
#include "map_fit.h"
#include "map_pan.h"
#include "equipped_charms.h"
#define TAG "DualSoulsRP"

// Function-entry RVAs are for the pinned 1.0.3 binary.  Object fields are no
// longer identified by RVAs or numeric offsets here: il2cpp_reflect resolves
// them against the runtime metadata at startup.
#define RVA_LABEL_STRING      0x036B1A9CULL
#define RVA_BUTTON_STRING     0x036B1E00ULL
#define RVA_ENSURE_STYLES     0x01B353CCULL
#define RVA_BOOT              0x01B31F38ULL
#define RVA_START_GAME        0x01B34D48ULL
#define RVA_TMP_OLD_SET_TEXT  0x01CF4118ULL
#define RVA_TWEAK_REFRESH     0x01B2254CULL
#define RVA_APPLY_CAMERA      0x01AFE058ULL
#define RVA_TAB_SLIDE_TICK    0x01AF6954ULL
#define RVA_HUD_LAYOUT        0x01AF2748ULL
#define RVA_ANY_RENDERER      0x01B05A74ULL
#define RVA_EFFECTIVE_ALPHA   0x01B05CB4ULL
#define RVA_CENTER_DIALOGUE   0x01B039E8ULL
#define RVA_POLL_TOUCH        0x01B1AEECULL
#define RVA_POLL_ITEM_TAP     0x01B1B7F8ULL
#define RVA_MAP_FRAME_TICK    0x01AFC364ULL
#define RVA_MAP_PINCH_TICK    0x01AFCA24ULL
#define RVA_BEC_BUILD_LIST    0x01C5CDDCULL
#define RVA_BEC_NOTCHES       0x01C5D298ULL
#define RVA_HKD_TICK          0x01B29A68ULL
#define RVA_GAME_MAP_LEVEL_READY 0x01C6481CULL

typedef enum {
  HOOK_LABEL, HOOK_BUTTON, HOOK_FONT, HOOK_BOOT, HOOK_START_GAME,
  HOOK_TMP_TEXT, HOOK_TWEAK_REFRESH, HOOK_HUD_LAYOUT, HOOK_APPLY_CAMERA,
  HOOK_TAB_SLIDE, HOOK_ANY_RENDERER, HOOK_EFFECTIVE_ALPHA,
  HOOK_CENTER_DIALOGUE, HOOK_POLL_TOUCH, HOOK_POLL_ITEM_TAP, HOOK_MAP_FRAME,
  HOOK_MAP_PINCH, HOOK_BEC_BUILD, HOOK_BEC_NOTCHES, HOOK_HKD_TICK
} HookId;

static GumInterceptor *g_interceptor;
static JavaVM *g_vm;
static jclass g_settings_class;
static int g_settings_hidden_logged, g_settings_shown;
static int g_recovery_state;
static void *g_hud_self, *g_poll_touch_self, *g_item_tap_self, *g_tick_self;
static void *g_map_self, *g_map_frame_center;
static void *g_dlg_diag_self;
static float g_item_tap_nx, g_item_tap_ny;
static float g_prev_camera_position[3];
static int g_prev_camera_position_ok;

// Java-side display settings, read by libhkgpu every frame.
static volatile int g_display_mode = 0, g_display_zoom = 100;
static volatile int g_display_dx = 0, g_display_dy = 0, g_display_aspect = 0;

JNIEXPORT void JNICALL
Java_com_radit_hkaux_RpDuoDisplaySettings_nativeConfigure(JNIEnv *env, jclass cls,
                                                            jint mode, jint zoom,
                                                            jint dx, jint dy,
                                                            jint aspect) {
  if (env && cls && !g_settings_class) g_settings_class = (jclass)(*env)->NewGlobalRef(env, cls);
  if (mode < 0 || mode > 2) mode = 0;
  if (zoom < 50 || zoom > 200) zoom = 100;
  if (dx < -500 || dx > 500) dx = 0;
  if (dy < -500 || dy > 500) dy = 0;
  if (aspect < 0 || aspect > 4) aspect = 0;
  g_display_mode = mode; g_display_zoom = zoom;
  g_display_dx = dx; g_display_dy = dy; g_display_aspect = aspect;
  rp_log(TAG, "display settings: mode=%d zoom=%d dx=%d dy=%d aspect=%d",
         (int)mode, (int)zoom, (int)dx, (int)dy, (int)aspect);
}

__attribute__((visibility("default"), used))
void hkrpduo_get_display_config(int *mode, int *zoom, int *dx, int *dy) {
  if (mode) *mode = g_display_mode;
  if (zoom) *zoom = g_display_zoom;
  if (dx) *dx = g_display_dx;
  if (dy) *dy = g_display_dy;
}

__attribute__((visibility("default"), used))
void hkrpduo_get_display_config2(int *mode, int *zoom, int *dx, int *dy, int *aspect) {
  hkrpduo_get_display_config(mode, zoom, dx, dy);
  if (aspect) *aspect = g_display_aspect;
}

static void request_overlay(const char *method, const char *success) {
  if (!g_vm) return;
  JNIEnv *env = NULL;
  int attached = 0;
  jint got = (*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6);
  if (got == JNI_EDETACHED) {
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK) return;
    attached = 1;
  } else if (got != JNI_OK || !env) return;
  if (!g_settings_class) {
    rp_log(TAG, "settings overlay: Java class not registered");
  } else {
    jmethodID fn = (*env)->GetStaticMethodID(env, g_settings_class, method, "()V");
    if (fn) (*env)->CallStaticVoidMethod(env, g_settings_class, fn);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: Java %s raised", method);
    } else if (fn) {
      rp_log(TAG, "settings overlay: %s", success);
    } else {
      (*env)->ExceptionClear(env);
      rp_log(TAG, "settings overlay: %s missing", method);
    }
  }
  if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

static void project_setup_once(void) {
  if (g_recovery_state) return;
  g_recovery_state = 1;
  void *app_class = find_class("UnityEngine", "Application");
  void *get_dir = app_class ? A.class_get_method(app_class, "get_persistentDataPath", 0) : NULL;
  if (!get_dir) { rp_log(TAG, "save recovery: persistentDataPath unavailable"); return; }
  void *exc = NULL;
  void *s = A.runtime_invoke(get_dir, NULL, NULL, &exc);
  if (exc || !s) { log_exception("Application.get_persistentDataPath", exc); return; }
  char *dir = managed_to_utf8(s);
  if (!dir) return;
  int n = hkrpduo_recover_saves(dir);
  rp_log(TAG, "save recovery at %s: %d slot(s) restored", dir, n);
  g_free(dir);
}

static int g_reflect_state;
static int g_level_ready_hook_tried;

// Metadata lookup and Gum replacement must run on the game's main callback
// after IL2CPP is attached; doing either on the startup helper thread is not
// safe while Unity is still initializing.
static void ensure_level_ready_protection(void) {
  if (g_level_ready_hook_tried || !g_interceptor || !g_lib_base) return;
  g_level_ready_hook_tried = 1;
  map_fit_install_level_ready_hook(g_interceptor, g_lib_base + RVA_GAME_MAP_LEVEL_READY);
}

// Metadata lookup needs the live Unity domain.  Resolve lazily on the first
// game callback (main thread) rather than touching IL2CPP from our helper
// thread while Unity is still starting.
static int ensure_runtime_layout(void) {
  if (g_reflect_state == 1) return 1;
  if (g_reflect_state < 0) return 0;
  if (hk_reflect_resolve()) {
    g_reflect_state = 1;
    return 1;
  }
  g_reflect_state = -1;
  rp_log(TAG, "FATAL: runtime field metadata unavailable; patch left inactive");
  return 0;
}

static void on_enter(GumInvocationContext *ic, gpointer user_data) {
  (void)user_data;
  HookId id = (HookId)GPOINTER_TO_INT(GUM_IC_GET_FUNC_DATA(ic, gpointer));
  if (!ensure_runtime_layout()) return;
  ensure_level_ready_protection();
  if (id == HOOK_HKD_TICK) {
    g_tick_self = gum_invocation_context_get_nth_argument(ic, 0);
    return;
  }
  if (id == HOOK_MAP_PINCH) {
    map_pan_before_pinch(gum_invocation_context_get_nth_argument(ic, 0));
    return;
  }
  if (id == HOOK_BEC_BUILD) {
    equipped_charms_build_enter(gum_invocation_context_get_nth_argument(ic, 0));
    return;
  }
  if (id == HOOK_BEC_NOTCHES) {
    equipped_charms_update_notches_enter(gum_invocation_context_get_nth_argument(ic, 0));
    return;
  }
  if (id == HOOK_HUD_LAYOUT) g_hud_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_MAP_FRAME) {
    g_map_self = gum_invocation_context_get_nth_argument(ic, 0);
    // Gum's leave callback does not reliably retain argument registers or the
    // caller's stack address.  Capture the ref argument on entry while it is
    // alive, and write through it on leave before the caller uses frameCenter.
    g_map_frame_center = gum_invocation_context_get_nth_argument(ic, 1);
    return;
  }
  if (id == HOOK_POLL_TOUCH) g_poll_touch_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_POLL_ITEM_TAP) {
    g_item_tap_self = gum_invocation_context_get_nth_argument(ic, 0);
    // ARM64 thiscall: HKDualScreen* in x0, float nx/ny in s0/s1.
    g_item_tap_nx = ic->cpu_context ? ic->cpu_context->v[0].s : -1.0f;
    g_item_tap_ny = ic->cpu_context ? ic->cpu_context->v[1].s : -1.0f;
  }
  if (id == HOOK_CENTER_DIALOGUE)
    g_dlg_diag_self = gum_invocation_context_get_nth_argument(ic, 0);
  if (id == HOOK_ANY_RENDERER)
    hud_tutorial_any_renderer_enter(gum_invocation_context_get_nth_argument(ic, 1));
  if (id == HOOK_EFFECTIVE_ALPHA)
    hud_tutorial_alpha_enter(gum_invocation_context_get_nth_argument(ic, 0));
  if (id == HOOK_FONT) {
    ensure_cjk_font();
    if (!g_settings_shown) { g_settings_shown = 1; request_overlay("showLauncher", "showLauncher requested at first launcher OnGUI"); }
    return;
  }
  if (id == HOOK_TWEAK_REFRESH) { ++g_tweak_refresh_depth; return; }
  if (id == HOOK_START_GAME) {
    if (!g_settings_hidden_logged) {
      g_settings_hidden_logged = 1;
      rp_log(TAG, "StartGame: hiding pre-launch display settings button");
    }
    request_overlay("hideLauncher", "hideLauncher requested");
    return;
  }
  if (id == HOOK_APPLY_CAMERA) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    void *cam = self && hkf.attr_cam ? *(void **)((char *)self + hkf.attr_cam) : NULL;
    if (cam && transform_world_position(component_transform(cam), g_prev_camera_position))
      g_prev_camera_position_ok = 1;
    map_pan_before_camera(self);
    return;
  }
  if (id == HOOK_TAB_SLIDE) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    if (!self || !hkf.slide_out || !hkf.slide_t || !hkf.slide_start_cam || !hkf.slide_cam_valid) return;
    void *outgoing = *(void **)((char *)self + hkf.slide_out);
    float *t = (float *)((char *)self + hkf.slide_t);
    unsigned char *valid = (unsigned char *)((char *)self + hkf.slide_cam_valid);
    if (!outgoing || *t >= 1.0f || *valid || !g_prev_camera_position_ok) return;
    // The upstream tab-change assignments were accidentally commented out;
    // restore the old-camera origin before TabSlideTick computes its offset.
    float *start = (float *)((char *)self + hkf.slide_start_cam);
    start[0] = g_prev_camera_position[0];
    start[1] = g_prev_camera_position[1];
    start[2] = g_prev_camera_position[2];
    *valid = 1;
    rp_log(TAG, "slide: captured outgoing camera start (%.4f,%.4f,%.4f)", start[0], start[1], start[2]);
    return;
  }
  if (id == HOOK_TMP_TEXT) {
    void *self = gum_invocation_context_get_nth_argument(ic, 0);
    void *str = gum_invocation_context_get_nth_argument(ic, 1);
    void *zh = zh_l10n_replace_tmp(self, str);
    if (zh) gum_invocation_context_replace_nth_argument(ic, 1, zh);
    return;
  }
  if (id == HOOK_BOOT) { project_setup_once(); return; }
  if (id == HOOK_LABEL || id == HOOK_BUTTON) {
    if (!zh_l10n_font_ready()) return;
    char *utf8 = managed_to_utf8(gum_invocation_context_get_nth_argument(ic, 0));
    if (!utf8) return;
    void *zh = translated_string(utf8);
    if (zh) gum_invocation_context_replace_nth_argument(ic, 0, zh);
    g_free(utf8);
  }
}

static void on_leave(GumInvocationContext *ic, gpointer user_data) {
  (void)user_data;
  HookId id = (HookId)GPOINTER_TO_INT(GUM_IC_GET_FUNC_DATA(ic, gpointer));
  if (id == HOOK_MAP_PINCH) {
    map_pan_after_pinch(NULL);
    return;
  }
  if (id == HOOK_BEC_BUILD) {
    equipped_charms_build_leave();
    return;
  }
  if (id == HOOK_HKD_TICK) {
    void *self = g_tick_self;
    g_tick_self = NULL;
    equipped_charms_observe(self);
    return;
  }
  if (id == HOOK_APPLY_CAMERA) {
    map_pan_after_camera(NULL);
    return;
  }
  if (id == HOOK_TMP_TEXT) {
    zh_l10n_reflow_tweak();
    return;
  }
  if (id == HOOK_TWEAK_REFRESH && g_tweak_refresh_depth > 0) { --g_tweak_refresh_depth; return; }
  if (id == HOOK_ANY_RENDERER) { hud_tutorial_any_renderer_leave(); return; }
  if (id == HOOK_EFFECTIVE_ALPHA) { hud_tutorial_alpha_leave(ic); return; }
  if (id == HOOK_CENTER_DIALOGUE) {
    void *self = g_dlg_diag_self;
    g_dlg_diag_self = NULL;
    if (self) dialogue_fix_on_center_leave(self);
    return;
  }
  if (id == HOOK_HUD_LAYOUT) {
    void *self = g_hud_self;
    g_hud_self = NULL;
    if (!self) return;
    hud_tutorial_reanchor_gear(self);
    menu_touch_update(self);
    hud_tutorial_align_area_title(self);
    charm_item_repair_details(self);
  } else if (id == HOOK_POLL_TOUCH) {
    void *self = g_poll_touch_self;
    g_poll_touch_self = NULL;
    if (self) {
      equipped_charms_observe(self);
      charm_item_repair_details(self);
    }
  } else if (id == HOOK_POLL_ITEM_TAP) {
    void *self = g_item_tap_self;
    g_item_tap_self = NULL;
    if (self) charm_item_accept_equipped_tap(self, g_item_tap_nx, g_item_tap_ny);
  } else if (id == HOOK_MAP_FRAME) {
    void *self = g_map_self;
    void *frame_center = g_map_frame_center;
    g_map_self = NULL;
    g_map_frame_center = NULL;
    if (self) map_fit_after_frame_tick(self, frame_center);
  }
}

static const char *hook_name(HookId id) {
  switch (id) {
    case HOOK_LABEL: return "GUILayout.Label(string)";
    case HOOK_BUTTON: return "GUILayout.Button(string)";
    case HOOK_FONT: return "HKBoot.EnsureStyles";
    case HOOK_BOOT: return "HKBoot.Boot";
    case HOOK_START_GAME: return "HKBoot.StartGame";
    case HOOK_TMP_TEXT: return "TMP_Text.set_text";
    case HOOK_TWEAK_REFRESH: return "RefreshTweaksPane";
    case HOOK_HUD_LAYOUT: return "PositionHudStrip";
    case HOOK_APPLY_CAMERA: return "ApplyCompanionCamera";
    case HOOK_TAB_SLIDE: return "TabSlideTick";
    case HOOK_ANY_RENDERER: return "AnyRendererDrawing";
    case HOOK_EFFECTIVE_ALPHA: return "EffectiveAlpha";
    case HOOK_CENTER_DIALOGUE: return "CenterDialogue";
    case HOOK_POLL_TOUCH: return "PollTouch";
    case HOOK_POLL_ITEM_TAP: return "PollItemTap";
    case HOOK_MAP_FRAME: return "MapFrameTick";
    case HOOK_MAP_PINCH: return "MapPinchTick";
    case HOOK_BEC_BUILD: return "BuildEquippedCharms.BuildCharmList";
    case HOOK_BEC_NOTCHES: return "BuildEquippedCharms.UpdateNotches";
    case HOOK_HKD_TICK: return "HKDualScreen.Tick";
    default: return "unknown";
  }
}

static void attach_hook(uintptr_t addr, HookId id, GumInvocationListener *listener) {
  if (!addr) return;
  GumAttachOptions options = {0};
  options.listener_function_data = GINT_TO_POINTER((int)id);
  GumAttachReturn r = gum_interceptor_attach(g_interceptor, GSIZE_TO_POINTER(addr), listener, &options);
  if (r != GUM_ATTACH_OK) rp_log(TAG, "gum attach failed for %s: %d", hook_name(id), (int)r);
  else rp_log(TAG, "hook installed: %s", hook_name(id));
}

static gpointer init_thread(gpointer unused) {
  (void)unused;
  for (int i = 0; i < 600; ++i) {
    void *h = dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
    if (h) { dlclose(h); break; }
    usleep(50000);
  }
  if (!hk_reflect_load()) { rp_log(TAG, "FATAL: cannot load IL2CPP API; launcher remains English"); return NULL; }
  uintptr_t base = g_lib_base;
  rp_log(TAG, "libil2cpp base=%p", (void *)base);
  g_interceptor = gum_interceptor_obtain();
  GumInvocationListener *l = gum_make_call_listener(on_enter, on_leave, NULL, NULL);
  gum_interceptor_begin_transaction(g_interceptor);
  attach_hook(base + RVA_ENSURE_STYLES, HOOK_FONT, l);
  attach_hook(base + RVA_BOOT, HOOK_BOOT, l);
  attach_hook(base + RVA_START_GAME, HOOK_START_GAME, l);
  attach_hook(base + RVA_LABEL_STRING, HOOK_LABEL, l);
  attach_hook(base + RVA_BUTTON_STRING, HOOK_BUTTON, l);
  attach_hook(base + RVA_TMP_OLD_SET_TEXT, HOOK_TMP_TEXT, l);
  attach_hook(base + RVA_TWEAK_REFRESH, HOOK_TWEAK_REFRESH, l);
  attach_hook(base + RVA_HUD_LAYOUT, HOOK_HUD_LAYOUT, l);
  attach_hook(base + RVA_APPLY_CAMERA, HOOK_APPLY_CAMERA, l);
  attach_hook(base + RVA_TAB_SLIDE_TICK, HOOK_TAB_SLIDE, l);
  attach_hook(base + RVA_ANY_RENDERER, HOOK_ANY_RENDERER, l);
  attach_hook(base + RVA_EFFECTIVE_ALPHA, HOOK_EFFECTIVE_ALPHA, l);
  attach_hook(base + RVA_CENTER_DIALOGUE, HOOK_CENTER_DIALOGUE, l);
  attach_hook(base + RVA_POLL_TOUCH, HOOK_POLL_TOUCH, l);
  attach_hook(base + RVA_POLL_ITEM_TAP, HOOK_POLL_ITEM_TAP, l);
  attach_hook(base + RVA_MAP_FRAME_TICK, HOOK_MAP_FRAME, l);
  attach_hook(base + RVA_MAP_PINCH_TICK, HOOK_MAP_PINCH, l);
  attach_hook(base + RVA_BEC_BUILD_LIST, HOOK_BEC_BUILD, l);
  attach_hook(base + RVA_BEC_NOTCHES, HOOK_BEC_NOTCHES, l);
  attach_hook(base + RVA_HKD_TICK, HOOK_HKD_TICK, l);
  gum_interceptor_end_transaction(g_interceptor);
  rp_log(TAG, "agent hooks committed (v1.2.4: map compass sync and native review optimizations)");
  return NULL;
}

__attribute__((constructor)) static void early_init(void) {
  rp_log(TAG, "libhkrpduo loaded (v1.2.4)");
  gum_init_embedded();
  pthread_t thread;
  if (pthread_create(&thread, NULL, init_thread, NULL) == 0) pthread_detach(thread);
  else rp_log(TAG, "FATAL: could not start patch init thread");
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
  (void)reserved;
  g_vm = vm;
  map_pan_set_vm(vm);
  return JNI_VERSION_1_6;
}
