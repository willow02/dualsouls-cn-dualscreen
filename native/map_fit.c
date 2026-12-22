#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <dlfcn.h>
#include "frida-gum.h"
#include "il2cpp_reflect.h"
#include "rp_log.h"
#include "map_fit.h"
#include "portable/hk_logic.h"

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
  static void *get_fn, *renderer_type;
  static int init_done;
  if (!init_done) {
    init_done = 1;
    void *klass = find_class("UnityEngine", "GameObject");
    if (klass) get_fn = A.class_get_method(klass, "GetComponentsInChildren", 2);
    void *renderer_class = find_class("UnityEngine", "Renderer");
    void *lib = A.handle ? A.handle : dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
    typedef void *(*class_get_type_fn)(void *);
    typedef void *(*type_get_object_fn)(const void *);
    class_get_type_fn cgt = lib ? (class_get_type_fn)dlsym(lib, "il2cpp_class_get_type") : NULL;
    type_get_object_fn tgo = lib ? (type_get_object_fn)dlsym(lib, "il2cpp_type_get_object") : NULL;
    // GetComponentsInChildren(Type, bool) needs the boxed System.Type object,
    // not the raw Il2CppClass pointer.  Pin once so GC cannot collect it.
    if (cgt && tgo && renderer_class) {
      renderer_type = tgo(cgt(renderer_class));
      if (renderer_type && A.gchandle_new) A.gchandle_new(renderer_type, 1);
    }
    if (!A.handle && lib) dlclose(lib);
  }
  if (!get_fn || !renderer_type) return 0;

  unsigned char include_inactive = 0;
  void *args[2] = {renderer_type, &include_inactive};
  void *exc = NULL;
  void *array = A.runtime_invoke(get_fn, game_object, args, &exc);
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

// Live GameMap state.  GameMap.LevelReady() clears originOffset/scene size and
// reads the raw tilemap dimensions.  Some rooms set those fields separately
// through SetManualTilemap / SetCustomCompassPos, so applying it to our mirror
// destroys the very state that places the compass. Keep the room inputs matched
// to the real component while leaving its own LevelReady untouched. Managed
// gm/pd/hero references come from the live singletons instead: the native map
// can retain an old PlayerData across HKTweaks.LoadState.
typedef struct MapRoomSnapshot {
  double values[HK_MAP_ROOM_VALUE_COUNT];
  void *door_scene, *door_map_zone, *current_scene;
} MapRoomSnapshot;

typedef struct MapRoomRefs {
  void *gm, *pd, *hero;
} MapRoomRefs;

typedef struct MapApi {
  void *gm_instance, *pd_instance, *hc_instance;
  void *comp_transform, *comp_go;
  void *gm_transition, *gm_tilemap;
  void *position_compass, *get_component;
  void *gmap_type;
  int obj_cached_ptr;
  int ready;
} MapApi;

static MapApi g_map_api;
static void (*g_original_level_ready)(void *, void *);
static int g_map_ready_replaced;

static int map_object_alive(void *obj) {
  if (!obj) return 0;
  if (g_map_api.obj_cached_ptr <= 0) return 1;
  return *(void * const *)((const char *)obj + g_map_api.obj_cached_ptr) != NULL;
}

static int map_api_ready(void) {
  if (g_map_api.ready) return 1;
  void *obj_cls = find_class("UnityEngine", "Object");
  void *gm_cls = find_class("", "GameManager");
  void *pd_cls = find_class("", "PlayerData");
  void *hc_cls = find_class("", "HeroController");
  void *comp_cls = find_class("UnityEngine", "Component");
  void *go_cls = find_class("UnityEngine", "GameObject");
  void *gmap_cls = find_class("", "GameMap");
  if (!obj_cls || !gm_cls || !pd_cls || !hc_cls || !comp_cls || !go_cls || !gmap_cls) return 0;
  g_map_api.obj_cached_ptr = hk_field(obj_cls, "m_CachedPtr");
  g_map_api.gm_instance = A.class_get_method(gm_cls, "get_instance", 0);
  g_map_api.pd_instance = A.class_get_method(pd_cls, "get_instance", 0);
  g_map_api.hc_instance = A.class_get_method(hc_cls, "get_instance", 0);
  g_map_api.comp_transform = A.class_get_method(comp_cls, "get_transform", 0);
  g_map_api.comp_go = A.class_get_method(comp_cls, "get_gameObject", 0);
  g_map_api.gm_transition = A.class_get_method(gm_cls, "get_IsInSceneTransition", 0);
  g_map_api.gm_tilemap = A.class_get_method(gm_cls, "get_tilemap", 0);
  g_map_api.position_compass = A.class_get_method(gmap_cls, "PositionCompass", 1);
  g_map_api.get_component = A.class_get_method(go_cls, "GetComponent", 1);
  // GameManager.gameMap is a GameObject.  GetComponent(Type) needs a managed
  // System.Type rather than an Il2CppClass*; pin the temporary type object for
  // the lifetime of this process.
  void *lib = A.handle ? A.handle : dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
  typedef void *(*class_get_type_fn)(void *);
  typedef void *(*type_get_object_fn)(const void *);
  class_get_type_fn class_type = lib ? (class_get_type_fn)dlsym(lib, "il2cpp_class_get_type") : NULL;
  type_get_object_fn type_object = lib ? (type_get_object_fn)dlsym(lib, "il2cpp_type_get_object") : NULL;
  if (class_type && type_object && A.gchandle_new) {
    g_map_api.gmap_type = type_object(class_type(gmap_cls));
    if (g_map_api.gmap_type) A.gchandle_new(g_map_api.gmap_type, 1);
  }
  if (!A.handle && lib) dlclose(lib);
  g_map_api.ready = g_map_api.obj_cached_ptr > 0 &&
      g_map_api.gm_instance && g_map_api.pd_instance && g_map_api.hc_instance &&
      g_map_api.comp_transform && g_map_api.comp_go && g_map_api.gm_transition &&
      g_map_api.gm_tilemap && g_map_api.position_compass && g_map_api.get_component && g_map_api.gmap_type;
  return g_map_api.ready;
}

static void *map_live_manager(void) {
  if (!map_api_ready()) return NULL;
  void *exc = NULL;
  void *gm = A.runtime_invoke(g_map_api.gm_instance, NULL, NULL, &exc);
  return (exc || !map_object_alive(gm)) ? NULL : gm;
}

static void *map_live_gamemanager(void) {
  void *gm = map_live_manager();
  if (!gm || !hkf.gm_game_map) return NULL;
  void *go = *(void **)((char *)gm + hkf.gm_game_map);
  if (!map_object_alive(go)) return NULL;
  void *exc = NULL;
  void *args[1] = {g_map_api.gmap_type};
  void *real = A.runtime_invoke(g_map_api.get_component, go, args, &exc);
  return (exc || !map_object_alive(real)) ? NULL : real;
}

static void *map_live_playerdata(void) {
  if (!map_api_ready() || !g_map_api.pd_instance) return NULL;
  void *exc = NULL;
  void *pd = A.runtime_invoke(g_map_api.pd_instance, NULL, NULL, &exc);
  return (exc || !pd) ? NULL : pd;
}

static void *map_live_hero_object(void) {
  if (!map_api_ready() || !g_map_api.hc_instance || !g_map_api.comp_go) return NULL;
  void *exc = NULL;
  void *hero_controller = A.runtime_invoke(g_map_api.hc_instance, NULL, NULL, &exc);
  if (exc || !map_object_alive(hero_controller)) return NULL;
  exc = NULL;
  void *hero = A.runtime_invoke(g_map_api.comp_go, hero_controller, NULL, &exc);
  return (exc || !map_object_alive(hero)) ? NULL : hero;
}

static void *map_live_real_for(void *self) {
  (void)self;
  return map_live_gamemanager();
}

static void map_room_read(void *map, MapRoomSnapshot *dst) {
  memset(dst, 0, sizeof(*dst));
  if (!map) return;
  dst->door_scene = hkf.gmap_door_scene ? *(void **)((char *)map + hkf.gmap_door_scene) : NULL;
  dst->door_map_zone = hkf.gmap_door_map_zone ? *(void **)((char *)map + hkf.gmap_door_map_zone) : NULL;
  dst->current_scene = hkf.gmap_cur_scene ? *(void **)((char *)map + hkf.gmap_cur_scene) : NULL;
  dst->values[0] = hkf.gmap_origin_x ? *(float *)((char *)map + hkf.gmap_origin_x) : 0.0f;
  dst->values[1] = hkf.gmap_origin_y ? *(float *)((char *)map + hkf.gmap_origin_y) : 0.0f;
  dst->values[2] = hkf.gmap_scene_w ? *(float *)((char *)map + hkf.gmap_scene_w) : 0.0f;
  dst->values[3] = hkf.gmap_scene_h ? *(float *)((char *)map + hkf.gmap_scene_h) : 0.0f;
  dst->values[4] = hkf.gmap_in_room ? (double)*(unsigned char *)((char *)map + hkf.gmap_in_room) : 0.0;
  dst->values[5] = hkf.gmap_door_x ? *(float *)((char *)map + hkf.gmap_door_x) : 0.0f;
  dst->values[6] = hkf.gmap_door_y ? *(float *)((char *)map + hkf.gmap_door_y) : 0.0f;
  dst->values[7] = hkf.gmap_door_origin_x ? *(float *)((char *)map + hkf.gmap_door_origin_x) : 0.0f;
  dst->values[8] = hkf.gmap_door_origin_y ? *(float *)((char *)map + hkf.gmap_door_origin_y) : 0.0f;
  dst->values[9] = hkf.gmap_door_scene_w ? *(float *)((char *)map + hkf.gmap_door_scene_w) : 0.0f;
  dst->values[10] = hkf.gmap_door_scene_h ? *(float *)((char *)map + hkf.gmap_door_scene_h) : 0.0f;
}

static void map_room_read_refs(void *map, MapRoomRefs *dst) {
  memset(dst, 0, sizeof(*dst));
  if (!map) return;
  dst->gm = hkf.gmap_gm ? *(void **)((char *)map + hkf.gmap_gm) : NULL;
  dst->pd = hkf.gmap_pd ? *(void **)((char *)map + hkf.gmap_pd) : NULL;
  dst->hero = hkf.gmap_hero ? *(void **)((char *)map + hkf.gmap_hero) : NULL;
}

static int map_room_offsets_ready(void) {
  return hkf.map_gm && hkf.gmap_gm && hkf.gmap_pd && hkf.gmap_hero &&
      hkf.gmap_origin_x && hkf.gmap_origin_y && hkf.gmap_scene_w && hkf.gmap_scene_h &&
      hkf.gmap_in_room && hkf.gmap_door_x && hkf.gmap_door_y &&
      hkf.gmap_door_scene && hkf.gmap_door_map_zone && hkf.gmap_door_origin_x &&
      hkf.gmap_door_origin_y && hkf.gmap_door_scene_w && hkf.gmap_door_scene_h &&
      hkf.gmap_cur_scene;
}

static void map_room_copy(void *clone, const MapRoomSnapshot *live,
                          const MapRoomRefs *refs, int refs_changed) {
  if (refs_changed && refs) {
    if (hkf.gmap_gm) *(void **)((char *)clone + hkf.gmap_gm) = refs->gm;
    if (hkf.gmap_pd) *(void **)((char *)clone + hkf.gmap_pd) = refs->pd;
    if (hkf.gmap_hero) *(void **)((char *)clone + hkf.gmap_hero) = refs->hero;
  }
  *(float *)((char *)clone + hkf.gmap_origin_x) = (float)live->values[0];
  *(float *)((char *)clone + hkf.gmap_origin_y) = (float)live->values[1];
  *(float *)((char *)clone + hkf.gmap_scene_w) = (float)live->values[2];
  *(float *)((char *)clone + hkf.gmap_scene_h) = (float)live->values[3];
  *(unsigned char *)((char *)clone + hkf.gmap_in_room) = live->values[4] != 0.0 ? 1 : 0;
  *(float *)((char *)clone + hkf.gmap_door_x) = (float)live->values[5];
  *(float *)((char *)clone + hkf.gmap_door_y) = (float)live->values[6];
  *(float *)((char *)clone + hkf.gmap_door_origin_x) = (float)live->values[7];
  *(float *)((char *)clone + hkf.gmap_door_origin_y) = (float)live->values[8];
  *(float *)((char *)clone + hkf.gmap_door_scene_w) = (float)live->values[9];
  *(float *)((char *)clone + hkf.gmap_door_scene_h) = (float)live->values[10];
  // Do not copy currentScene/currentScenePos from the real component. The
  // clone resolves its own child object in PositionCompass; a real-map child
  // is outside this tree, and currentScenePos is a computed output rather than
  // an input to mirror.
  // Door state is replaced wholesale, including a cleared value. Copying only
  // non-null names would leave a door from the previously viewed room behind.
  if (hkf.gmap_door_scene) *(void **)((char *)clone + hkf.gmap_door_scene) = live->door_scene;
  if (hkf.gmap_door_map_zone) *(void **)((char *)clone + hkf.gmap_door_map_zone) = live->door_map_zone;
}

static void *map_component_gameobject(void *component) {
  if (!map_object_alive(component) || !map_api_ready() || !g_map_api.comp_go) return NULL;
  void *exc = NULL;
  void *go = A.runtime_invoke(g_map_api.comp_go, component, NULL, &exc);
  return (exc || !map_object_alive(go)) ? NULL : go;
}

static int map_object_is_within(void *object, void *root_object) {
  if (!map_object_alive(object) || !map_object_alive(root_object)) return 0;
  if (object == root_object) return 1;
  void *node = gameobject_transform(object);
  void *root = gameobject_transform(root_object);
  return map_object_alive(node) && map_object_alive(root) && transform_is_within(node, root);
}

static int map_component_transform_valid(void *component) {
  if (!map_object_alive(component) || !map_api_ready() || !g_map_api.comp_transform) return 0;
  void *exc = NULL;
  void *transform = A.runtime_invoke(g_map_api.comp_transform, component, NULL, &exc);
  return !exc && map_object_alive(transform);
}

static int map_live_settled(void *gm) {
  if (!map_object_alive(gm) || !hkf.gm_game_state || !hkf.gm_scene_name || !map_api_ready()) return 0;
  if (*(int *)((char *)gm + hkf.gm_game_state) != 4) return 0; // GameState.PLAYING
  void *exc = NULL;
  void *box = A.runtime_invoke(g_map_api.gm_transition, gm, NULL, &exc);
  if (exc || !box || *(unsigned char *)((char *)box + 16)) return 0;
  exc = NULL;
  void *tilemap = A.runtime_invoke(g_map_api.gm_tilemap, gm, NULL, &exc);
  if (exc || !map_object_alive(tilemap)) return 0;
  return 1;
}

// Returns 1 when the real component was consulted and handled this call.
static int map_sync_compass(void *self, void *clone, int from_level_ready, void *level_ready_method) {
  (void)self;
  if (!map_object_alive(clone) || !map_room_offsets_ready() || !map_api_ready()) return 0;
  void *gm = map_live_manager();
  void *real = map_live_gamemanager();
  if (!gm || !real || real == clone) return 0;

  MapRoomSnapshot live, copied;
  MapRoomRefs live_refs, copied_refs;
  map_room_read(real, &live);
  map_room_read(clone, &copied);
  map_room_read_refs(clone, &copied_refs);
  // gm/pd/hero are live process singletons, never snapshots on realMapGm.
  // HKTweaks.LoadState can replace PlayerData while the native GameMap keeps
  // pointing at the previous save; copying that stale pd into the clone makes
  // the UI and the native map disagree about equip charms, including Wayward
  // Compass. Read all three from their live instances for every sync.
  live_refs.gm = gm;
  live_refs.pd = map_live_playerdata();
  live_refs.hero = map_live_hero_object();
  const int live_refs_ok = live_refs.gm && live_refs.pd && live_refs.hero;
  const int live_ok = hk_map_room_values_usable(live.values);
  const int clone_ok = hk_map_room_values_usable(copied.values);

  static void *last_real, *last_clone, *last_scene, *last_scene_name;
  static int last_refs_ok, logs;
  int refs_changed = !last_refs_ok || last_real != real || last_clone != clone;
  if (live_refs_ok && (copied_refs.gm != live_refs.gm || copied_refs.pd != live_refs.pd ||
                       copied_refs.hero != live_refs.hero)) refs_changed = 1;
  void *gm_scene = *(void **)((char *)gm + hkf.gm_scene_name);
  int scene_changed = !last_refs_ok || last_scene != live.current_scene || last_scene_name != gm_scene;
  int door_changed = copied.door_scene != live.door_scene ||
      copied.door_map_zone != live.door_map_zone;
  void *clone_game_object = map_component_gameobject(clone);
  int bad_clone_scene = !map_object_is_within(copied.current_scene, clone_game_object);
  int settled = map_live_settled(gm);
  if (from_level_ready) settled = 1; // synchronous setup must leave a usable mirror
  int action = hk_map_room_sync_action(copied.values, live.values, refs_changed,
                                       scene_changed, door_changed, bad_clone_scene,
                                       settled, live_ok, clone_ok);
  last_real = real; last_clone = clone; last_scene = live.current_scene;
  last_scene_name = gm_scene; last_refs_ok = 1;

  if (action & HK_MAP_SYNC_LIVE) {
    map_room_copy(clone, &live, live_refs_ok ? &live_refs : NULL, refs_changed);
    void *exc = NULL;
    int positioned = 0;
    // Every LIVE decision is a real input transition or a broken clone scene.
    // Position exactly once in that frame; a steady room has no LIVE action.
    // Unlike the old guard, refs_changed/scene_changed must not postpone this
    // to the next frame: output currentScenePos is no longer compared.
    if ((from_level_ready || settled) && gm_scene && map_component_transform_valid(clone)) {
      unsigned char shade = 0;
      void *args[1] = {&shade};
      A.runtime_invoke(g_map_api.position_compass, clone, args, &exc);
      positioned = (exc == NULL);
    }
    // A transiently missing manager name, Transform, or managed exception must
    // not consume the transition that requested this sync; retry next frame.
    if (!positioned) last_refs_ok = 0;
    if (logs < 12) {
      ++logs;
      rp_log(TAG, "map compass sync (%s): scene=%p refs=%d changed=%d door=%d badScene=%d positioned=%d origin=(%.2f,%.2f) size=(%.2f,%.2f) inRoom=%d err=%d",
             from_level_ready ? "LevelReady-protected" : "live", gm_scene, refs_changed, scene_changed,
             door_changed, bad_clone_scene, positioned,
             live.values[0], live.values[1], live.values[2], live.values[3], (int)live.values[4],
             exc != NULL);
    }
    return 1;
  }
  if ((action & HK_MAP_SYNC_FALLBACK) && from_level_ready) {
    // Only when the real map has no usable geometry do we allow the clone to
    // execute the original initialization.
    if (g_original_level_ready) g_original_level_ready(clone, level_ready_method);
    return 1;
  }
  return action != 0;
}

static void map_level_ready_replacement(void *self, void *method) {
  if (!map_object_alive(self)) {
    if (g_original_level_ready) g_original_level_ready(self, method);
    return;
  }
  void *real = map_live_real_for(self);
  int live_valid = 0;
  if (real && real != self && map_room_offsets_ready()) {
    MapRoomSnapshot live;
    map_room_read(real, &live);
    live_valid = hk_map_room_values_usable(live.values);
  }
  if (live_valid && real != self && map_api_ready()) {
    // Always bypass the destructive clone reset when the real map is valid,
    // even if the mirror already matches and no copy is needed this call.
    map_sync_compass(NULL, self, 1, method);
    return;
  }
  if (g_original_level_ready) g_original_level_ready(self, method);
}

int map_fit_install_level_ready_hook(GumInterceptor *interceptor, uintptr_t addr) {
  if (!interceptor || !addr || !map_api_ready()) return 0;
  GumReplaceReturn r = gum_interceptor_replace(interceptor, GSIZE_TO_POINTER(addr),
      (gpointer)map_level_ready_replacement, (gpointer *)&g_original_level_ready, NULL);
  if (r != GUM_REPLACE_OK || !g_original_level_ready) {
    rp_log(TAG, "GameMap.LevelReady protection unavailable (GumReplaceReturn=%d)", (int)r);
    return 0;
  }
  g_map_ready_replaced = 1;
  rp_log(TAG, "hook installed: GameMap.LevelReady (clone-only protection)");
  return 1;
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
  if (!map_object_alive(map_clone)) return;
  // hkf.map_clone is HKDualScreen's GameObject root (used by TryMapBounds and
  // the renderer scan below). Geometry fields and the LevelReady hook belong
  // to the GameMap component at hkf.map_gm; passing the root here would treat
  // GameObject memory as a GameMap and make refs_changed stay true forever.
  void *map_gm = hkf.map_gm ? *(void **)((char *)self + hkf.map_gm) : NULL;
  if (map_object_alive(map_gm)) map_sync_compass(self, map_gm, 0, NULL);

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
