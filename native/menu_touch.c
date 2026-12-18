// Build hit rectangles for the cloned Mod pane from the live renderers.
// The native GPU bridge consumes them; upstream's selection / second-tap logic
// is deliberately untouched.
#include <android/log.h>
#include <dlfcn.h>
#include <stddef.h>
#include <string.h>
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "portable/hk_logic.h"
#include "menu_touch.h"
#define TAG "DualSoulsRP"

typedef void (*hk_menu_reset_fn)(void);
typedef void (*hk_menu_add_fn)(float, float, float, float, float, float);
static hk_menu_reset_fn g_menu_reset;
static hk_menu_add_fn g_menu_add;
static int g_menu_touch_logged;

static void menu_touch_import(void) {
  static void *gpu;
  if (!g_menu_reset) {
    if (!gpu) gpu = dlopen("libhkgpu.so", RTLD_NOW | RTLD_GLOBAL);
    if (!gpu) gpu = dlopen("libhkgpu.so", RTLD_NOW | RTLD_GLOBAL | RTLD_NOLOAD);
    if (gpu) {
      g_menu_reset = (hk_menu_reset_fn)dlsym(gpu, "hkMenuTouchReset");
      g_menu_add = (hk_menu_add_fn)dlsym(gpu, "hkMenuTouchAdd");
    }
  }
}

void menu_touch_update(void *self) {
  menu_touch_import();
  if (!self || !g_menu_reset || !g_menu_add) return;
  if (!hkf.tweaks_open) return; // reflection unavailable: do not touch memory
  if (!*(unsigned char *)((char *)self + hkf.tweaks_open)) {
    g_menu_reset();
    g_menu_touch_logged = 0;
    return;
  }
  void *cam = *(void **)((char *)self + hkf.attr_cam);
  float s = 0.0f, asp = 0.0f, cp[3] = {0};
  if (!cam || !camera_orthographic_size(cam, &s) || s < 0.01f ||
      !camera_aspect(cam, &asp) || asp < 0.01f ||
      !transform_world_position(component_transform(cam), cp)) {
    g_menu_reset();
    return;
  }
  // No assumed 1240:1080 logical aspect here: the live camera is authoritative.
  const double halfW = (double)s * asp;
  const double halfH = (double)s;
  const double cam2[2] = { (double)cp[0], (double)cp[1] };
  g_menu_reset();
  int nlog = 0;
  // Action renderers are found from the three actual objects, not a range of
  // magic row indices.  Hidden/disabled or zero-bound objects are skipped.
  const int act_offs[3] = { hkf.tw_act_save_r, hkf.tw_act_load_r, hkf.tw_act_del_r };
  for (int i = 0; i < 3; ++i) {
    if (!act_offs[i]) continue;
    void *r = *(void **)((char *)self + act_offs[i]);
    float fb[6];
    double b[6];
    if (!r || !renderer_enabled(r) || !renderer_world_bounds(r, fb)) continue;
    for (int k = 0; k < 6; ++k) b[k] = fb[k];
    double nx = 0.0, ny = 0.0;
    if (!hk_menu_target_from_bounds(b, cam2, halfW, halfH, 0.16, 0.84, &nx, &ny)) continue;
    g_menu_add(0.82f, (float)ny, 0.20f, 0.034f, (float)nx, (float)ny);
    if (!g_menu_touch_logged) {
      ++nlog;
      rp_log(TAG, "menu touch target action %d renderer=(%.4f,%.4f) -> norm=(%.4f,%.4f)", i, fb[0], fb[1], nx, ny);
    }
  }
  if (!hkf.tweak_rows) return;
  void *list = *(void **)((char *)self + hkf.tweak_rows);
  if (list) {
    void *items = *(void **)((char *)list + 0x10);
    int n = *(int *)((char *)list + 0x18);
    // The list itself determines its length.  Only reject a corrupt header.
    if (items && n > 0 && n < 1000000) {
      for (int i = 0; i < n; ++i) {
        char *it = (char *)items + 0x20 + (size_t)i * 24;
        void *r = *(void **)(it + 8);
        int id = *(int *)(it + 16);
        float fb[6];
        if (!r || !renderer_world_bounds(r, fb)) continue;
        // A cloned TMP's Renderer.bounds is often a zero-extent box at its
        // pivot (and empty until its first mesh update).  It is still the
        // object and pivot the game's expanded-box hit test uses.  Take the
        // centre directly instead of rejecting zero extents: doing the latter
        // silently dropped almost every visible Mod row from the touch table.
        double nx = 0.5 + ((double)fb[0] - cam2[0]) / (2.0 * halfW);
        double ny = 0.5 - ((double)fb[1] - cam2[1]) / (2.0 * halfH);
        if (ny < 0.18 || ny > 0.84 || nx < 0.0 || nx > 0.7) continue;
        g_menu_add(0.32f, (float)ny, 0.32f, 0.039f, (float)nx, (float)ny);
        if (!g_menu_touch_logged) {
          ++nlog;
          rp_log(TAG, "menu touch target row id=%d anchor=(%.4f,%.4f) -> norm=(%.4f,%.4f)", id, fb[0], fb[1], nx, ny);
        }
      }
    }
  }
  if (!g_menu_touch_logged) {
    g_menu_touch_logged = 1;
    rp_log(TAG, "menu touch targets installed (camera=(%.3f,%.3f) ortho=%.3f aspect=%.3f rows/targets=%d)",
           cp[0], cp[1], s, asp, nlog);
  }
}
