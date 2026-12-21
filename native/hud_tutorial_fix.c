#include <android/log.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "hud_tutorial_fix.h"
#define TAG "DualSoulsRP"

static int g_gate_depth, g_gate_fix_logs;
static void *g_gate_root, *g_gate_renderer;
static int g_gear_fix_logs;

void hud_tutorial_any_renderer_enter(void *root) {
  g_gate_root = root;
  ++g_gate_depth;
}

void hud_tutorial_any_renderer_leave(void) {
  if (g_gate_depth > 0) --g_gate_depth;
}

void hud_tutorial_alpha_enter(void *renderer) { g_gate_renderer = renderer; }

void hud_tutorial_alpha_leave(GumInvocationContext *ic) {
  if (g_gate_depth <= 0 || !g_gate_root || !g_gate_renderer || !ic) return;
  // Focus_prompt_temp contains an effects particle named "New Game Object".
  // Its alpha remains 1 after the prompt has disappeared.  The upstream
  // effective-alpha gate then keeps the whole lower panel hidden until a
  // scene change.  Ignore only that residual child while it is being tested;
  // all actually displayed children still control the normal fade.
  GumArm64CpuContext *cpu = (GumArm64CpuContext *)ic->cpu_context;
  if (!cpu) return;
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

void hud_tutorial_reanchor_gear(void *self) {
  if (!self || !hkf.gear_t || !hkf.stats_r || !hkf.attr_cam) return;
  if (!*(unsigned char *)((char *)self + hkf.hud_gear_ok)) return;
  void *gear = *(void **)((char *)self + hkf.gear_t);
  void *fps = *(void **)((char *)self + hkf.stats_r);
  void *cam = *(void **)((char *)self + hkf.attr_cam);
  float s = 0.0f, p[3], b[6];
  if (!camera_orthographic_size(cam, &s) || s <= 0.1f ||
      !transform_world_position(gear, p) || !renderer_world_bounds(fps, b)) return;
  float old_x = p[0], old_y = p[1];
  float target_x = b[0];
  // Keep the same on-screen gap as tabs change orthographic size.  The
  // original code uses a world-space maximum FPS half-width and a fixed
  // world-space 0.55 gap, both of which made the gear move between tabs.
  float target_y = b[1] + 0.1556f * s;
  if (fabsf(target_x - old_x) < 5.0f && fabsf(target_y - old_y) < 5.0f) {
    p[0] = target_x;
    p[1] = target_y;
    if (transform_set_world_position(gear, p) && g_gear_fix_logs < 8 &&
        (fabsf(target_x - old_x) > 0.005f || fabsf(target_y - old_y) > 0.005f)) {
      ++g_gear_fix_logs;
      rp_log(TAG, "gear re-anchored s=%.4f old=(%.4f,%.4f) new=(%.4f,%.4f)",
             s, old_x, old_y, target_x, target_y);
    }
  }
}

void hud_tutorial_align_area_title(void *self) {
  if (!self || !hkf.area_name_tmp || !hkf.area_name_t) return;
  // Both objects belong to the HKDualScreen instance supplied by this
  // invocation.  Do not cache a TMP_Text across scene/session teardown.
  void *title = *(void **)((char *)self + hkf.area_name_tmp);
  void *tr = *(void **)((char *)self + hkf.area_name_t);
  if (!title) return;
  if (!tr) tr = component_transform(title);
  if (!tr) return;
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
  if (!bounds_fn || !scale_fn || !pos_fn || !setpos_fn) return;
  void *exc = NULL;
  void *bv = A.runtime_invoke(bounds_fn, title, NULL, &exc);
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
  // TMP bounds are local; Transform scale maps them into attrCam pixels.
  float right_extent = (b[0] + b[3]) * sc[0];
  if (!(right_extent > 0.0f) || right_extent > 5.0f) return;
  pos[0] = pos[0] - right_extent - 0.10f;
  void *args[1] = { pos };
  exc = NULL;
  A.runtime_invoke(setpos_fn, tr, args, &exc);
  static float last_extent = -1.0f;
  if (fabsf(last_extent - right_extent) > 0.01f) {
    last_extent = right_extent;
    rp_log(TAG, "area title right-aligned: measuredRightExtent=%.4f newX=%.4f",
           right_extent, pos[0]);
  }
}
