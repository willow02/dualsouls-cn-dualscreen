#include <math.h>
#include <stdint.h>
#include <string.h>
#include <dlfcn.h>
#include "frida-gum.h"
#include "il2cpp_reflect.h"
#include "rp_log.h"
#include "map_fit.h"

#define TAG "DualSoulsRP"
#define MAP_FIT_MAX_RECTS 1024

typedef struct MapRect {
  float min_x, max_x, min_y, max_y;
} MapRect;

static int map_rect_valid(const MapRect *r) {
  return isfinite(r->min_x) && isfinite(r->max_x) && isfinite(r->min_y) &&
         isfinite(r->max_y) && r->max_x >= r->min_x && r->max_y >= r->min_y &&
         (r->max_x - r->min_x) + (r->max_y - r->min_y) > 1e-5f;
}

static int map_rect_touches(const MapRect *a, const MapRect *b, float tolerance) {
  return a->min_x <= b->max_x + tolerance && b->min_x <= a->max_x + tolerance &&
         a->min_y <= b->max_y + tolerance && b->min_y <= a->max_y + tolerance;
}

static float map_rect_overlap(const MapRect *a, const MapRect *b) {
  float w = fminf(a->max_x, b->max_x) - fmaxf(a->min_x, b->min_x);
  float h = fminf(a->max_y, b->max_y) - fmaxf(a->min_y, b->min_y);
  return w > 0.0f && h > 0.0f ? w * h : 0.0f;
}

static int map_name_contains_ci(const char *name, const char *needle) {
  if (!name || !needle || !*needle) return 0;
  for (const char *p = name; *p; ++p) {
    const char *a = p;
    const char *b = needle;
    while (*a && *b) {
      char ca = *a, cb = *b;
      if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
      if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
      if (ca != cb) break;
      ++a;
      ++b;
    }
    if (!*b) return 1;
  }
  return 0;
}

static int map_name_is_marker(const char *name) {
  // Same non-map categories as TryMapBounds. These are UI overlays/icons, not
  // room art, so they must not affect framing even when near the current map.
  return map_name_contains_ci(name, "pin") ||
         map_name_contains_ci(name, "marker") ||
         map_name_contains_ci(name, "shade") ||
         map_name_contains_ci(name, "compass") ||
         map_name_contains_ci(name, "flame") ||
         map_name_contains_ci(name, "glow");
}

// Snapshot enabled, non-marker Renderer world bounds below the map clone.  The
// managed TryMapBounds accumulates every one of these, including quickly-
// switched areas whose sprites are still enabled in the clone.  Keeping the
// individual rectangles lets us select only the cluster belonging to the
// area-fit rectangle instead of assigning all game regions one common camera.
static int map_collect_rects(void *game_object, MapRect *rects, int capacity) {
  if (!game_object || !rects || capacity <= 0) return 0;
  void *klass = find_class("UnityEngine", "GameObject");
  void *get = klass ? A.class_get_method(klass, "GetComponentsInChildren", 2) : NULL;
  void *renderer_class = find_class("UnityEngine", "Renderer");
  void *lib = dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
  typedef void *(*class_get_type_fn)(void *);
  typedef void *(*type_get_object_fn)(const void *);
  class_get_type_fn cgt = lib ? (class_get_type_fn)dlsym(lib, "il2cpp_class_get_type") : NULL;
  type_get_object_fn tgo = lib ? (type_get_object_fn)dlsym(lib, "il2cpp_type_get_object") : NULL;
  // GetComponentsInChildren(Type, bool) needs the boxed System.Type object,
  // not the raw Il2CppClass pointer.
  void *renderer_type = (cgt && tgo && renderer_class) ? tgo(cgt(renderer_class)) : NULL;
  if (!get || !renderer_type) return 0;

  unsigned char include_inactive = 0;
  void *args[2] = {renderer_type, &include_inactive};
  void *exc = NULL;
  void *array = A.runtime_invoke(get, game_object, args, &exc);
  if (exc || !array) return 0;
  const int base = (int)A.array_header_size();
  size_t n = *(size_t *)((char *)array + base - sizeof(size_t));
  if (n > 100000) return 0;

  int kept = 0;
  for (size_t i = 0; i < n && kept < capacity; ++i) {
    void *renderer = *(void **)((char *)array + base + i * sizeof(void *));
    if (!renderer || !renderer_enabled(renderer)) continue;
    float b[6]; // world center xyz, extents xyz
    if (!renderer_world_bounds(renderer, b)) continue;
    MapRect r = {b[0] - fabsf(b[3]), b[0] + fabsf(b[3]),
                 b[1] - fabsf(b[4]), b[1] + fabsf(b[4])};
    if (!map_rect_valid(&r)) continue;
    char *name = diagnostic_object_name(renderer);
    int skip = map_name_is_marker(name);
    g_free(name);
    if (!skip) rects[kept++] = r;
  }
  return kept;
}

// When the all-renderer union is grossly larger than the game's own area fit,
// some enabled renderers belong to previously shown areas.  Pick the connected
// rectangle cluster with the greatest overlap with the current area-fit box,
// then retain nearby labels/overlays belonging to that same cluster.  This is
// based only on live geometry and produces a centre plus the same 5% fit
// margin used by TryMapBounds. No area id, room name or special-case constant.
static int map_filtered_cluster(int n, const MapRect *rects, float area_cx,
                                float area_cy, float area_ortho, float aspect,
                                float *out_cx, float *out_cy, float *out_ortho,
                                int *out_members) {
  if (n <= 0 || !(area_ortho > 0.0f) || !(aspect > 0.0f)) return 0;
  unsigned char assigned[MAP_FIT_MAX_RECTS];
  unsigned char queue[MAP_FIT_MAX_RECTS];
  if (n > MAP_FIT_MAX_RECTS) return 0;
  memset(assigned, 0, sizeof(assigned));
  const float half_w = area_ortho * aspect;
  MapRect area = {area_cx - half_w, area_cx + half_w,
                  area_cy - area_ortho, area_cy + area_ortho};
  const float touch_tol = 0.10f;

  int best_seed = -1;
  float best_overlap = 0.0f;
  // Evaluate each component's overlap.  Components are small (tens of map
  // rects), so a simple flood over the snapshot is cheap and deterministic.
  for (int s = 0; s < n; ++s) {
    if (assigned[s]) continue;
    int head = 0, tail = 0;
    queue[tail++] = (unsigned char)s;
    assigned[s] = 1;
    MapRect component = rects[s];
    while (head < tail) {
      MapRect cur = rects[queue[head++]];
      if (cur.min_x < component.min_x) component.min_x = cur.min_x;
      if (cur.max_x > component.max_x) component.max_x = cur.max_x;
      if (cur.min_y < component.min_y) component.min_y = cur.min_y;
      if (cur.max_y > component.max_y) component.max_y = cur.max_y;
      for (int j = 0; j < n; ++j) {
        if (assigned[j] || !map_rect_touches(&cur, &rects[j], touch_tol)) continue;
        assigned[j] = 1;
        queue[tail++] = (unsigned char)j;
      }
    }
    float overlap = map_rect_overlap(&component, &area);
    if (overlap > best_overlap) {
      best_overlap = overlap;
      best_seed = s;
    }
  }
  if (best_seed < 0 || !(best_overlap > 0.0f)) return 0;

  memset(assigned, 0, sizeof(assigned));
  int head = 0, tail = 0;
  unsigned char members[MAP_FIT_MAX_RECTS];
  memset(members, 0, sizeof(members));
  queue[tail++] = (unsigned char)best_seed;
  assigned[best_seed] = 1;
  MapRect bounds = rects[best_seed];
  members[best_seed] = 1;
  while (head < tail) {
    MapRect cur = rects[queue[head++]];
    for (int j = 0; j < n; ++j) {
      if (assigned[j] || !map_rect_touches(&cur, &rects[j], touch_tol)) continue;
      assigned[j] = 1;
      members[j] = 1;
      queue[tail++] = (unsigned char)j;
      if (rects[j].min_x < bounds.min_x) bounds.min_x = rects[j].min_x;
      if (rects[j].max_x > bounds.max_x) bounds.max_x = rects[j].max_x;
      if (rects[j].min_y < bounds.min_y) bounds.min_y = rects[j].min_y;
      if (rects[j].max_y > bounds.max_y) bounds.max_y = rects[j].max_y;
    }
  }

  // Include enabled local map titles / nearby overlays. They are not required
  // to touch room art, so use their centre against a modest padded real-art
  // box, never against the over-broad area-fit rectangle.
  const float pad = fmaxf(0.75f, fmaxf(bounds.max_x - bounds.min_x,
                                       bounds.max_y - bounds.min_y) * 0.08f);
  MapRect neighborhood = {bounds.min_x - pad, bounds.max_x + pad,
                          bounds.min_y - pad, bounds.max_y + pad};
  MapRect final_bounds = bounds;
  int member_count = tail;
  for (int i = 0; i < n; ++i) {
    if (members[i]) continue;
    float cx = (rects[i].min_x + rects[i].max_x) * 0.5f;
    float cy = (rects[i].min_y + rects[i].max_y) * 0.5f;
    if (cx < neighborhood.min_x || cx > neighborhood.max_x ||
        cy < neighborhood.min_y || cy > neighborhood.max_y) continue;
    members[i] = 1;
    ++member_count;
    if (rects[i].min_x < final_bounds.min_x) final_bounds.min_x = rects[i].min_x;
    if (rects[i].max_x > final_bounds.max_x) final_bounds.max_x = rects[i].max_x;
    if (rects[i].min_y < final_bounds.min_y) final_bounds.min_y = rects[i].min_y;
    if (rects[i].max_y > final_bounds.max_y) final_bounds.max_y = rects[i].max_y;
  }

  float ex = (final_bounds.max_x - final_bounds.min_x) * 0.5f;
  float ey = (final_bounds.max_y - final_bounds.min_y) * 0.5f;
  if (!(ex > 0.0f) || !(ey > 0.0f) || ex > 70.0f || ey > 70.0f) return 0;
  *out_cx = (final_bounds.min_x + final_bounds.max_x) * 0.5f;
  *out_cy = (final_bounds.min_y + final_bounds.max_y) * 0.5f;
  *out_ortho = fmaxf(ey, ex / aspect) * 1.05f;
  if (out_members) *out_members = member_count;
  return isfinite(*out_ortho) && *out_ortho >= 0.5f;
}

// Bounded post-layout correction, not a replacement of the map controller.
// TryMapBounds is useful in the normal case. Some restored/switched areas keep
// renderers from several earlier quick-maps enabled, so its all-renderer union
// is not the current map. Prefer a tighter genuine visible union; when that
// union is abnormally broad, isolate the connected cluster overlapping the
// game's area-fit rectangle. Pinch, pan and RESET still operate on FitResult.
void map_fit_after_frame_tick(void *self, void *frame_center) {
  if (!self || !hkf.map_clone || !hkf.fit || !hkf.fit_center ||
      !hkf.fit_ortho || !hkf.fit_valid || !hkf.map_fit_is_area) return;
  int tab = *(int *)((char *)self + hkf.tab);
  // COMP_MAP is 0 (COMP_INV is 1, COMP_CHARM is 2) in HKDualScreen.
  if (tab != 0) return;
  int is_area = *(unsigned char *)((char *)self + hkf.map_fit_is_area);
  void *map_clone = *(void **)((char *)self + hkf.map_clone);
  if (!map_clone) return;

  static void *try_map_bounds;
  if (!try_map_bounds) {
    void *klass = find_class("", "HKDualScreen");
    if (klass) try_map_bounds = A.class_get_method(klass, "TryMapBounds", 3);
  }
  if (!try_map_bounds) return;

  float center[3] = {0.0f, 0.0f, 0.0f};
  float fit_ortho = 0.0f;
  void *args[3] = {map_clone, center, &fit_ortho};
  void *exc = NULL;
  void *boxed = A.runtime_invoke(try_map_bounds, self, args, &exc);
  if (!is_area) return;
  if (exc || !boxed || !*(unsigned char *)((char *)boxed + 16)) return;
  if (!isfinite(center[0]) || !isfinite(center[1]) ||
      !isfinite(center[2]) || !isfinite(fit_ortho) || fit_ortho < 0.5f)
    return;

  float *old_center = (float *)((char *)self + hkf.fit_center);
  float *old_ortho = (float *)((char *)self + hkf.fit_ortho);
  if (!isfinite(*old_ortho) || *old_ortho < 0.5f ||
      fit_ortho >= *old_ortho - 1e-4f) {
    static int cluster_logs;
    // The union can be many times larger than the legitimate area fit when
    // old-area quick-map sprites stayed enabled. Filter only in that abnormal
    // case; compact normal unions keep their already proven path.
    if (fit_ortho > *old_ortho * 1.5f) {
      MapRect rects[MAP_FIT_MAX_RECTS];
      int n = map_collect_rects(map_clone, rects, MAP_FIT_MAX_RECTS);
      void *cam = hkf.attr_cam ? *(void **)((char *)self + hkf.attr_cam) : NULL;
      float aspect = 0.0f;
      if (cam) camera_aspect(cam, &aspect);
      if (!(aspect > 0.0f)) aspect = 4.0f / 3.0f;
      float fc_x = 0.0f, fc_y = 0.0f, fc_ortho = 0.0f;
      int members = 0;
      if (map_filtered_cluster(n, rects, old_center[0], old_center[1],
                               *old_ortho, aspect, &fc_x, &fc_y, &fc_ortho,
                               &members) && fc_ortho < fit_ortho * 0.85f) {
        if (cluster_logs < 8) {
          ++cluster_logs;
          rp_log(TAG, "map fit: current-area cluster members=%d/%d center=(%.4f,%.4f) ortho=%.4f replaces area=(%.4f,%.4f,%.4f) and all-enabled union=%.4f",
                 members, n, fc_x, fc_y, fc_ortho, old_center[0], old_center[1],
                 *old_ortho, fit_ortho);
        }
        old_center[0] = fc_x;
        old_center[1] = fc_y;
        old_center[2] = center[2];
        *old_ortho = fc_ortho;
        *(unsigned char *)((char *)self + hkf.fit_valid) = 1;
        if (frame_center) {
          float *dst = (float *)frame_center;
          dst[0] = fc_x; dst[1] = fc_y; dst[2] = center[2];
        }
        return;
      }
    }
    static int keep_logs;
    static float last_area_ortho = -1.0f;
    if (keep_logs < 4 && fabsf(last_area_ortho - *old_ortho) > 0.01f) {
      ++keep_logs;
      last_area_ortho = *old_ortho;
      rp_log(TAG, "map fit: keeping area fit ortho=%.4f (renderer union ortho=%.4f was not tighter)",
             *old_ortho, fit_ortho);
    }
    return;
  }
  static int logs;
  if (logs < 8 && fabsf(*old_ortho - fit_ortho) > 0.01f) {
    ++logs;
    rp_log(TAG, "map fit: tighter visible bounds center=(%.4f,%.4f) ortho=%.4f replaces area fit center=(%.4f,%.4f) ortho=%.4f",
           center[0], center[1], fit_ortho, old_center[0], old_center[1], *old_ortho);
  }
  old_center[0] = center[0];
  old_center[1] = center[1];
  old_center[2] = center[2];
  *old_ortho = fit_ortho;
  *(unsigned char *)((char *)self + hkf.fit_valid) = 1;
  // Stay on the area-fit camera branch: it alone applies live pinch zoom
  // (mapUserZoom) and pan (mapUserPan) and the frame's inner-rect centre.
  // MapFrameTick already copied the old fit.center into the caller's Vector3.
  if (frame_center) {
    float *dst = (float *)frame_center;
    dst[0] = center[0]; dst[1] = center[1]; dst[2] = center[2];
  }
}
