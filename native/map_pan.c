// Runtime-bound, zoom-independent bottom-map panning.
#include <jni.h>
#include <math.h>
#include <string.h>
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "portable/hk_logic.h"
#include "map_pan.h"
#define TAG "DualSoulsRP"

// At the clamp boundary this fraction of the smaller of map / viewport stays
// on screen.  It is a geometry policy, not a room, item id or pixel offset.
#define MAP_VISIBLE_FRACTION 0.50

static JavaVM *g_map_vm;
static jclass g_aux_class;
static jmethodID g_touch_count, g_t0x, g_t0y;

// One MapPinchTick -> ApplyCompanionCamera live frame of state.  Unity runs
// both methods on its main thread; no cross-thread sharing is introduced.
static int g_pinch_live, g_camera_live;
static void *g_pinch_self;
static float g_saved_zoom, g_saved_pan_x, g_saved_pan_y;
static int g_zoom_was_bridged, g_pan_is_suppressed;
static void *g_camera_self;
static float g_desired_pan_x, g_desired_pan_y;
static int g_pan_logs, g_clamp_logs, g_bridge_logs;
static int g_drag_at_base, g_last_tab = -1;
// A 1x drag is carried by our camera pass even after the finger lifts, since
// the original still squeezes pan to zero at zoom 1.  Keep that bridge until
// the game's own RESET, area reset or our page reset takes over.
static int g_base_pan_active;
// During the original RESET glide, let it animate the desired pan/zoom but
// supply the 1x camera translation it would otherwise discard.  On the exact
// final frame (resetAnimT reaches 1), do not put a tiny previous-frame
// interpolation remainder back: that was the sticky-RESET bug.
static int g_reset_anim_live, g_reset_just_completed;
// Identity of the HKDualScreen that owns the transient state above.  A new
// session/new instance must never inherit a held 1x pan or an in-flight glide.
static void *g_pan_hkd;
static int g_pan_session_logs;

void map_pan_set_vm(JavaVM *vm) { g_map_vm = vm; }

static void map_pan_reset_state(void) {
  g_pinch_live = 0;
  g_camera_live = 0;
  g_pinch_self = NULL;
  g_camera_self = NULL;
  g_saved_zoom = 0.0f;
  g_saved_pan_x = 0.0f;
  g_saved_pan_y = 0.0f;
  g_zoom_was_bridged = 0;
  g_pan_is_suppressed = 0;
  g_desired_pan_x = 0.0f;
  g_desired_pan_y = 0.0f;
  g_drag_at_base = 0;
  g_last_tab = -1;
  g_base_pan_active = 0;
  g_reset_anim_live = 0;
  g_reset_just_completed = 0;
}

static void map_pan_track_session(void *self) {
  if (!self || self == g_pan_hkd) return;
  if (g_pan_hkd && g_pan_session_logs < 8) {
    ++g_pan_session_logs;
    rp_log(TAG, "map pan: HKDualScreen session changed; reset transient state");
  }
  g_pan_hkd = self;
  map_pan_reset_state();
}

static int map_touch_api(JNIEnv **out_env, int *attached) {
  *attached = 0;
  *out_env = NULL;
  if (!g_map_vm) return 0;
  JNIEnv *env = NULL;
  jint got = (*g_map_vm)->GetEnv(g_map_vm, (void **)&env, JNI_VERSION_1_6);
  if (got == JNI_EDETACHED) {
    if ((*g_map_vm)->AttachCurrentThread(g_map_vm, &env, NULL) != JNI_OK ||
        !env) return 0;
    *attached = 1;
  } else if (got != JNI_OK || !env) return 0;
  if (!g_aux_class) {
    jclass local = (*env)->FindClass(env, "com/radit/hkaux/HKAux");
    if (local) {
      g_aux_class = (jclass)(*env)->NewGlobalRef(env, local);
      (*env)->DeleteLocalRef(env, local);
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  }
  if (g_aux_class && !g_touch_count) {
    g_touch_count = (*env)->GetStaticMethodID(env, g_aux_class, "getTouchCount", "()I");
    g_t0x = (*env)->GetStaticMethodID(env, g_aux_class, "getT0X", "()F");
    g_t0y = (*env)->GetStaticMethodID(env, g_aux_class, "getT0Y", "()F");
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  }
  if (!g_aux_class || !g_touch_count || !g_t0x || !g_t0y) {
    if (*attached) (*g_map_vm)->DetachCurrentThread(g_map_vm);
    *out_env = NULL;
    *attached = 0;
    return 0;
  }
  *out_env = env;
  return 1;
}

static int map_touch_read(int *count, float *nx, float *ny) {
  JNIEnv *env = NULL;
  int attached = 0;
  if (!map_touch_api(&env, &attached)) return 0;
  *count = (*env)->CallStaticIntMethod(env, g_aux_class, g_touch_count);
  if ((*env)->ExceptionCheck(env)) {
    (*env)->ExceptionClear(env);
    if (attached) (*g_map_vm)->DetachCurrentThread(g_map_vm);
    return 0;
  }
  if (*count == 1) {
    *nx = (*env)->CallStaticFloatMethod(env, g_aux_class, g_t0x);
    *ny = (*env)->CallStaticFloatMethod(env, g_aux_class, g_t0y);
    if ((*env)->ExceptionCheck(env)) {
      (*env)->ExceptionClear(env);
      if (attached) (*g_map_vm)->DetachCurrentThread(g_map_vm);
      return 0;
    }
  }
  if (attached) (*g_map_vm)->DetachCurrentThread(g_map_vm);
  return 1;
}

static int map_fields_ready(void) {
  return hkf.map_user_zoom && hkf.map_user_pan && hkf.drag_last_n &&
         hkf.drag_last_valid && hkf.map_reset_r && hkf.layout_map_pinch &&
         hkf.layout_tab_band && hkf.tweaks_open && hkf.attr_cam && hkf.cfg;
}

static float *map_zoom(void *self) {
  return (float *)((char *)self + hkf.map_user_zoom);
}

static float *map_pan(void *self) {
  return (float *)((char *)self + hkf.map_user_pan);
}

// Same geometry as the game's map RESET hit target: the live renderer's
// world-space bounds expanded by the original 0.6 unit thumb pad.  Only a
// single-finger drag is excluded here; the original clean-tap handler still
// presses RESET as before.
static int map_touch_on_reset(void *self, float nx, float ny) {
  void *renderer = *(void **)((char *)self + hkf.map_reset_r);
  void *camera = *(void **)((char *)self + hkf.attr_cam);
  if (!renderer || !camera || !renderer_enabled(renderer)) return 0;
  float b[6] = {0};
  float o = 0.0f, a = 0.0f;
  float cp[3] = {0};
  void *ct = component_transform(camera);
  if (!renderer_world_bounds(renderer, b) || !transform_world_position(ct, cp) ||
      !camera_orthographic_size(camera, &o) || !camera_aspect(camera, &a) ||
      !(o > 0.0f) || !(a > 0.0f) || !isfinite(nx) || !isfinite(ny) ||
      !(b[3] > 0.0f) || !(b[4] > 0.0f))
    return 0;
  // attrCam covers the complete bottom panel (rect 0..1) in the shipped
  // layout.  HKAux's getT0X/Y were mapped into that viewport by libhkgpu.
  float wx = cp[0] + (nx - 0.5f) * 2.0f * o * a;
  float wy = cp[1] + (0.5f - ny) * 2.0f * o;
  return wx >= b[0] - b[3] - 0.6f && wx <= b[0] + b[3] + 0.6f &&
         wy >= b[1] - b[4] - 0.6f && wy <= b[1] + b[4] + 0.6f;
}

void map_pan_before_pinch(void *self) {
  g_pinch_live = 0;
  g_zoom_was_bridged = g_pan_is_suppressed = 0;
  g_drag_at_base = 0;
  if (!self) return;
  map_pan_track_session(self);
  if (!map_fields_ready()) return;
  if (*(int *)((char *)self + hkf.tab) != 0) return;
  float *zoom = map_zoom(self);
  float *pan = map_pan(self);
  if (!isfinite(*zoom) || !isfinite(pan[0]) || !isfinite(pan[1])) return;
  g_pinch_self = self;
  g_saved_zoom = *zoom;
  g_saved_pan_x = pan[0];
  g_saved_pan_y = pan[1];
  g_pinch_live = 1;

  void *cfg = *(void **)((char *)self + hkf.cfg);
  if (!cfg || *(int *)((char *)cfg + hkf.layout_map_pinch) != 1) return;
  const float band = *(float *)((char *)cfg + hkf.layout_tab_band);
  const int tweaks_open = *(unsigned char *)((char *)self + hkf.tweaks_open) != 0;
  int tc = 0;
  float nx = -1.0f, ny = -1.0f;
  if (!map_touch_read(&tc, &nx, &ny)) return;
  if (tc >= 2) g_base_pan_active = 0;
  if (tc != 1) return;
  if (tweaks_open || !isfinite(nx) || !isfinite(ny) || nx < 0.0f ||
      ny < 0.0f || !(ny < band)) {
    // Above-band touches are already ignored by the game.  In the tab band a
    // zoomed map used to pan even while the Mod menu was open or a RESET drag
    // began; restore that frame's pre-gesture pan after the original runs.
    if (tweaks_open || (ny < band && map_touch_on_reset(self, nx, ny)))
      g_pan_is_suppressed = 1;
    return;
  }
  if (map_touch_on_reset(self, nx, ny)) {
    g_pan_is_suppressed = 1;
    return;
  }
  if (*zoom <= 1.01f) {
    // Only the gate changes.  The original MapPinchTick computes the
    // screen-space delta using the live camera scale, records dragLastN and
    // clears/sets dragLastValid exactly as for a zoomed map; its pinch and
    // RESET-animation paths are untouched.  Restore the real zoom on return.
    *zoom = 1.02f;
    g_zoom_was_bridged = 1;
    g_drag_at_base = 1;
    g_base_pan_active = 1;
    if (g_bridge_logs < 4) {
      ++g_bridge_logs;
      rp_log(TAG, "map pan: original drag path enabled at 1x (realZoom=%.5f)",
             g_saved_zoom);
    }
  }
}

void map_pan_after_pinch(void *self) {
  // Gum leave callbacks cannot be relied on to retain the argument register.
  // on_enter stored the validated receiver for this exact live frame.
  if (!self) self = g_pinch_self;
  if (!g_pinch_live) return;
  g_pinch_live = 0;
  if (!self || self != g_pinch_self || !map_fields_ready()) return;
  float *zoom = map_zoom(self);
  if (g_zoom_was_bridged) {
    *zoom = g_saved_zoom;
    g_zoom_was_bridged = 0;
  }
  if (g_pan_is_suppressed) {
    float *pan = map_pan(self);
    pan[0] = g_saved_pan_x;
    pan[1] = g_saved_pan_y;
    *(unsigned char *)((char *)self + hkf.drag_last_valid) = 0;
    g_pan_is_suppressed = 0;
  }
  g_reset_just_completed = 0;
  if (hkf.reset_anim_t) {
    const float reset_t = *(float *)((char *)self + hkf.reset_anim_t);
    if (reset_t >= 1.0f) {
      if (g_reset_anim_live) g_reset_just_completed = 1;
      g_reset_anim_live = 0;
    } else {
      // The original has started or is advancing its own RESET glide.
      g_reset_anim_live = 1;
      g_base_pan_active = 0;
    }
  }
}

// The original reset-on-area-change resets zoom, pan and the pinch/drag
// latches.  A tab switch does not run SetupMap again, so mirror that same
// full reset once, on the transition away from the map.  This is deliberately
// independent of whether the last frame was at 1x or zoomed.
static void map_reset_on_leave(void *self) {
  float *zoom = map_zoom(self);
  float *pan = map_pan(self);
  *zoom = 1.0f;
  pan[0] = 0.0f;
  pan[1] = 0.0f;
  *(unsigned char *)((char *)self + hkf.drag_last_valid) = 0;
  if (hkf.drag_last_n) {
    float *last = (float *)((char *)self + hkf.drag_last_n);
    last[0] = 0.0f;
    last[1] = 0.0f;
  }
  if (hkf.pinch_last_dist)
    *(float *)((char *)self + hkf.pinch_last_dist) = -1.0f;
  if (hkf.reset_anim_t)
    *(float *)((char *)self + hkf.reset_anim_t) = 1.0f;
  if (hkf.reset_start_zoom)
    *(float *)((char *)self + hkf.reset_start_zoom) = 1.0f;
  if (hkf.reset_start_pan) {
    float *start = (float *)((char *)self + hkf.reset_start_pan);
    start[0] = start[1] = 0.0f;
  }
  g_base_pan_active = 0;
  g_reset_anim_live = 0;
  g_reset_just_completed = 0;
}

void map_pan_before_camera(void *self) {
  g_camera_live = 0;
  if (!self) return;
  map_pan_track_session(self);
  if (!map_fields_ready()) return;
  const int current_tab = *(int *)((char *)self + hkf.tab);
  if (current_tab != g_last_tab) {
    if (current_tab != 0 && g_last_tab == 0) map_reset_on_leave(self);
    g_last_tab = current_tab;
  }
  if (current_tab != 0 || !hkf.fit_ortho ||
      !hkf.fit_valid || !hkf.map_fit_is_area ||
      !*(unsigned char *)((char *)self + hkf.fit_valid) ||
      !*(unsigned char *)((char *)self + hkf.map_fit_is_area)) return;
  float *pan = map_pan(self);
  if (!isfinite(pan[0]) || !isfinite(pan[1])) return;
  g_camera_self = self;
  g_desired_pan_x = pan[0];
  g_desired_pan_y = pan[1];
  g_camera_live = 1;
}

void map_pan_after_camera(void *self) {
  if (!self) self = g_camera_self;
  if (!self) return;
  map_pan_track_session(self);
  if (!g_camera_live) return;
  g_camera_live = 0;
  if (self != g_camera_self || !map_fields_ready()) return;
  if (*(int *)((char *)self + hkf.tab) != 0) return;
  void *camera = *(void **)((char *)self + hkf.attr_cam);
  float *pan = map_pan(self);
  const float old_x = pan[0], old_y = pan[1];
  // A same-tab area change may call the game's own ResetMapView without
  // recreating HKDualScreen.  Once both live pan values and our saved target
  // are zero on a non-drag frame, no 1x gesture remains to bridge.
  if (!g_drag_at_base && old_x == 0.0f && old_y == 0.0f &&
      g_desired_pan_x == 0.0f && g_desired_pan_y == 0.0f) {
    g_base_pan_active = 0;
  }
  if (g_reset_just_completed) {
    g_reset_just_completed = 0;
    return;
  }
  // At the final RESET glide frame or on releasing a pinch, the original snaps
  // both fields to exactly zero.  Do not re-apply the prior frame's tiny
  // interpolation remainder: without this, RESET stayed visible forever.
  // A genuine 1x drag is the only case where original applies zero and the
  // desired pan must still be bridged back as camera translation.
  if (!g_base_pan_active && !g_reset_anim_live &&
      old_x == 0.0f && old_y == 0.0f) return;
  const float fit = *(float *)((char *)self + hkf.fit_ortho);
  float o = 0.0f, aspect = 0.0f;
  if (!camera || !camera_orthographic_size(camera, &o) ||
      !camera_aspect(camera, &aspect) || !(o > 0.0f) || !(aspect > 0.0f) ||
      !(fit > 0.5f) || !isfinite(fit) || !isfinite(old_x) || !isfinite(old_y))
    return;
  // TryMapBounds returns max(extY, extX/aspect) * 1.05.  The actual visible
  // map is enclosed by that square after removing the 5% fit padding.  Use
  // both world half extents and the final live camera size, never a fixed
  // area, room, zoom level or pixel bound.
  const double content_half_h = fit / 1.05;
  const double content_half_w = content_half_h * aspect;
  const double view_half_h = o;
  const double view_half_w = o * aspect;
  double max_x = 0.0, max_y = 0.0, new_x = 0.0, new_y = 0.0;
  if (!hk_map_pan_limits(content_half_w, content_half_h, view_half_w, view_half_h,
                         MAP_VISIBLE_FRACTION, &max_x, &max_y) ||
      !hk_map_clamp_pan(g_desired_pan_x, g_desired_pan_y, max_x, max_y,
                        &new_x, &new_y))
    return;
  const float fx = (float)new_x, fy = (float)new_y;
  if (!isfinite(fx) || !isfinite(fy)) return;
  float *zoom = map_zoom(self);
  if (g_pan_logs < 8) {
    ++g_pan_logs;
    rp_log(TAG, "map pan bounds: zoom=%.4f contentHalf=(%.4f,%.4f) viewHalf=(%.4f,%.4f) maxPan=(%.4f,%.4f) visible=%.2f",
           *zoom, content_half_w, content_half_h, view_half_w, view_half_h,
           max_x, max_y, (double)MAP_VISIBLE_FRACTION);
  }
  if (fabs((double)fx - g_desired_pan_x) > 1e-5 ||
      fabs((double)fy - g_desired_pan_y) > 1e-5) {
    if (g_clamp_logs < 8) {
      ++g_clamp_logs;
      rp_log(TAG, "map pan clamp: desired=(%.4f,%.4f) -> (%.4f,%.4f) max=(%.4f,%.4f)",
             g_desired_pan_x, g_desired_pan_y, new_x, new_y, max_x, max_y);
    }
  }
  // The original camera pass used its zoom-only squeeze (zero at 1x).  Put
  // our dynamically bounded pan back and move the camera by the difference
  // from what that pass actually applied.  Offsets, inner-Y and Z stay owned
  // by the game.
  pan[0] = fx;
  pan[1] = fy;
  float pos[3] = {0};
  void *tr = component_transform(camera);
  if (tr && transform_world_position(tr, pos)) {
    pos[0] += fx - old_x;
    pos[1] += fy - old_y;
    transform_set_world_position(tr, pos);
  }
}
