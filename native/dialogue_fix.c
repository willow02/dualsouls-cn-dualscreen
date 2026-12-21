// Native-only NPC dialogue layout stabilization and speaker-name reveal gate.
#include <android/log.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "frida-gum.h"
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "zh_l10n.h"
#include "portable/hk_logic.h"
#include "dialogue_fix.h"
#define TAG "DualSoulsRP"
static void *g_dlg_name_seen_clone;
static int g_dlg_name_phase, g_dlg_name_stable, g_dlg_name_prev_valid, g_dlg_name_gate_logs;
// Final-speaker-name placement is compared in normalized bottom-screen space.
// 0.0001 of either axis is about 0.13 horizontal or 0.10 vertical reference
// pixels at 1280x960.
static float g_dlg_name_prev_norm[2], g_dlg_name_prev_scale;
static const float DIALOGUE_NAME_STABLE_NORM = 0.0001f;
static int g_dlg_frame_active, g_dlg_text_phase, g_dlg_text_hold_calls, g_dlg_text_logs;
static void *g_dlg_text_object;

// All pointers below are raw IL2CPP objects owned by HKDualScreen.  The game
// may recycle its dialogue clones when a conversation closes, so never carry
// their addresses (or a half-finished reveal phase) into the next dialogue.
static void dialogue_reset_name_gate(void) {
  g_dlg_name_phase = 0;
  g_dlg_name_seen_clone = NULL;
  g_dlg_name_stable = 0;
  g_dlg_name_prev_valid = 0;
}

static void dialogue_reset_frame_cache(void) {
  g_dlg_frame_active = 0;
  g_dlg_text_object = NULL;
  g_dlg_text_phase = 0;
  g_dlg_text_hold_calls = 0;
}

static int dialogue_is_open(const void *self) {
  if (!self || HKD_DLG_OPEN <= 0) return 0;
  return *(const unsigned char *)((const char *)self + HKD_DLG_OPEN) != 0;
}

static void stabilize_dialogue_frame(void *self) {
  if (!self) return;
  if (!HKD_DLG_OPEN || !dialogue_is_open(self)) {
    dialogue_reset_frame_cache();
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
    // diagnostic_object_name() returns a GLib-owned string from
    // g_utf16_to_utf8().  It must be released with the matching GLib
    // allocator: passing it to libc free() hits the wrong heap on Android and
    // aborts on the first NPC dialogue frame.  zh_l10n/hud_tutorial already
    // use g_free() for the same owned strings.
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
    int line_count = tmp_text_line_count(tmp);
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
      double shift = hk_dialogue_shift_x(rp[0], measured_cx, frame_x, bias, 0.0, 30.0);
      if (fabs(shift) <= 0.0001) {
        aligned = 1;
      } else {
        rp[0] += (float)shift;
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

void dialogue_fix_on_center_leave(void *self) {
    if (!self) return;
    // CenterDialogue has just placed the bottom-screen speaker-name clone.
    // Its source card has an opening slide, and for one frame an empty TMP
    // bounds fallback makes the clone shrink to its 30% floor and dip towards
    // the middle.  Those samples cannot be repaired by a little smoothing:
    // any visible intermediate frame is the jump the user sees.  Gate only
    // the renderers and reveal the unmodified finished layout once it settles.

    // CenterDialogue is also called while a conversation is fading out.
    // Once the open flag is clear, the clones may already be retired; do not
    // inspect, hide, or reposition any of their renderers/TMP components.
    if (!dialogue_is_open(self)) {
      dialogue_reset_name_gate();
      dialogue_reset_frame_cache();
      return;
    }
    stabilize_dialogue_frame(self);
    if (!dialogue_is_open(self)) {
      dialogue_reset_name_gate();
      return;
    }
    void *clone = *(void **)((char *)self + HKD_DLG_NAME_CLONE);
    int routed = *(unsigned char *)((char *)self + HKD_DLG_NAME_ROUTED);
    if (!routed || !clone) {
      dialogue_reset_name_gate();
      return;
    }
    if (g_dlg_name_seen_clone != clone) {
      dialogue_reset_name_gate();
      g_dlg_name_seen_clone = clone;
    }
    if (g_dlg_name_phase == 2) return;
    g_dlg_name_phase = 1;
    void *cam = *(void **)((char *)self + HKD_PROMPT_CAMERA);
    if (!cam) {
      dialogue_reset_name_gate();
      return;
    }
    static void *g_clone_local;
    float cl[3] = {0}, cp[3] = {0}, camp[3] = {0}, s = 0.0f;
    float asp = 0.0f;
    int gl = transform_vec3_get(clone, "get_localScale", &g_clone_local, cl);
    int gcp = transform_world_position(clone, cp);
    int gs = camera_orthographic_size(cam, &s) && camera_aspect(cam, &asp) && asp > 0.01f;
    int gcamp = transform_world_position(component_transform(cam), camp);
    if (gl && gcp && gs && gcamp && s > 0.01f) {
      float nx = 0.0f, ny = 0.0f;
      double ndx = 0.0, ndy = 0.0;
      if (hk_world_to_norm((double)cp[0], (double)cp[1],
                           (double)camp[0], (double)camp[1],
                           (double)s * (double)asp, (double)s,
                           &ndx, &ndy)) {
        nx = (float)ndx;
        ny = (float)ndy;
        if (g_dlg_name_prev_valid &&
            fabsf(nx - g_dlg_name_prev_norm[0]) < DIALOGUE_NAME_STABLE_NORM &&
            fabsf(ny - g_dlg_name_prev_norm[1]) < DIALOGUE_NAME_STABLE_NORM &&
            fabsf(cl[0] - g_dlg_name_prev_scale) < 0.0001f) {
          ++g_dlg_name_stable;
        } else {
          g_dlg_name_stable = 0;
        }
        g_dlg_name_prev_norm[0] = nx;
        g_dlg_name_prev_norm[1] = ny;
        g_dlg_name_prev_scale = cl[0];
        g_dlg_name_prev_valid = 1;
      } else {
        g_dlg_name_stable = 0;
        g_dlg_name_prev_valid = 0;
      }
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
          rp_log(TAG, "speaker name gate: revealed at settled top-left screenNorm=(%.4f,%.4f) scale=%.4f", nx, ny, cl[0]);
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
