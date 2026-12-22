// IL2CPP ABI bindings, runtime field lookup and shared managed-object access.
#include <android/log.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "frida-gum.h"
#include "rp_log.h"
#include "il2cpp_reflect.h"

#define TAG "DualSoulsRP"

Il2CppApi A;
uintptr_t g_lib_base;
HkFieldOffsets hkf;

void log_exception(const char *where, void *ex) {
  if (!ex) return;
  if (!A.format_exception) { rp_log(TAG, "%s: managed exception %p", where, ex); return; }
  char buf[512] = {0};
  A.format_exception(ex, buf, (int)sizeof(buf) - 1);
  rp_log(TAG, "%s: managed exception: %.480s", where, buf);
}

void *find_class(const char *ns, const char *name) {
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

char *managed_to_utf8(void *str) {
  if (!str) return NULL;
  // Il2CppString: object(16), int32 length, UTF-16 code units.
  const uint32_t len = *(const uint32_t *)((const char *)str + 16);
  // A managed string can arrive through late-bound reflection.  Reject an
  // implausible length before handing it to GLib, which would otherwise trust
  // it and read far past the object.
  if (len > 0x100000u) return NULL;
  const gunichar2 *chars = (const gunichar2 *)((const char *)str + 20);
  return g_utf16_to_utf8(chars, (glong)len, NULL, NULL, NULL);
}

// Diagnostics only: read the UnityEngine.Object name of a TMP component.
// This distinguishes the HKDualScreen clone ("F_AreaName") from the game's
// original map labels, which share the same TMP class and text setter.
char *diagnostic_object_name(void *obj) {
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
void *component_transform(void *component) {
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

void *gameobject_transform(void *game_object) {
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

int transform_world_position(void *tr, float out[3]) {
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

int transform_set_world_position(void *tr, const float pos[3]) {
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
int transform_point(void *tr, const float point[3], float out[3]) {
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

int transform_child_count(void *tr) {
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

void *transform_get_child(void *tr, int index) {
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

// Ownership test for TMP components harvested by the localization hook.
// Several unrelated menus use the same object names ("Text Name"/"Text Desc"):
// only the HKDualScreen clone rooted at paneClone is ours to re-layout.  Walk
// the engine's own parent links rather than guessing object or hierarchy
// offsets, and fail closed if the hierarchy cannot be read.
int transform_is_within(void *tr, void *ancestor) {
  static void *get_parent;
  if (!get_parent) {
    void *klass = find_class("UnityEngine", "Transform");
    if (klass) get_parent = A.class_get_method(klass, "get_parent", 0);
  }
  if (!get_parent || !tr || !ancestor) return 0;
  void *cur = tr;
  for (int depth = 0; depth < 128 && cur; ++depth) {
    if (cur == ancestor) return 1;
    void *exc = NULL;
    void *parent = A.runtime_invoke(get_parent, cur, NULL, &exc);
    if (exc || !parent) return 0;
    cur = parent;
  }
  return 0;
}

int renderer_world_bounds(void *renderer, float out[6]) {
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

int tmp_text_set_alpha(void *text, float alpha) {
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

int camera_orthographic_size(void *camera, float *out) {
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

int camera_aspect(void *camera, float *out) {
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
int transform_vec3_get(void *tr, const char *method_name, void **cache, float out[3]) {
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

int tmp_preferred_width(void *text, float *out) {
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

int tmp_text_bounds(void *text, float out[6]) {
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

int tmp_text_tight_bounds(void *text, float out[6]) {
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

// Read the reflected layout line count without baking in TMP's private field
// offsets.  If either optional field was not resolved, callers get the same
// neutral zero-line fallback as an uninitialized TMP_TextInfo.
int tmp_text_line_count(void *text) {
  if (!text || !hkf.tmp_text_info || !hkf.tmp_line_count) return 0;
  void *info = *(void **)((char *)text + hkf.tmp_text_info);
  if (!info) return 0;
  int lines = *(int *)((char *)info + hkf.tmp_line_count);
  return lines > 0 && lines < 100000 ? lines : 0;
}

void *new_managed_string(const char *utf8) {
  if (!A.string_new || !utf8) return NULL;
  return A.string_new(utf8);
}

int renderer_enabled(void *renderer) {
  static void *fn;
  if (!renderer) return 0;
  if (!fn) {
    void *klass = find_class("UnityEngine", "Renderer");
    if (klass) fn = A.class_get_method(klass, "get_enabled", 0);
  }
  if (!fn) return 0;
  void *exc = NULL;
  void *box = A.runtime_invoke(fn, renderer, NULL, &exc);
  int enabled = !exc && box && (*(unsigned char *)((char *)box + 16) != 0);
  if (exc) log_exception("Renderer.get_enabled", exc);
  return enabled;
}

int hk_field(void *klass, const char *name) {
  if (!klass || !name || !A.class_get_field_from_name || !A.field_get_offset) return 0;
  void *field = A.class_get_field_from_name(klass, name);
  if (!field) {
    rp_log(TAG, "reflection: field not found: %s", name);
    return 0;
  }
  size_t off = A.field_get_offset(field);
  if (off == 0 || off > 0x100000) {
    rp_log(TAG, "reflection: invalid offset for %s (%zu)", name, off);
    return 0;
  }
  return (int)off;
}

int hk_reflect_load(void) {
  rp_log(TAG, "reflection: opening libil2cpp.so");
  A.handle = dlopen("libil2cpp.so", RTLD_NOW | RTLD_GLOBAL);
  if (!A.handle) {
    rp_log(TAG, "dlopen libil2cpp.so failed: %s", dlerror());
    return 0;
  }
  int good = 1;
#define LOAD(name, symbol) do { \
    A.name = (name##_t)dlsym(A.handle, symbol); \
    if (!A.name) { rp_log(TAG, "missing IL2CPP export %s", symbol); good = 0; } \
  } while (0)
  LOAD(domain_get, "il2cpp_domain_get");
  LOAD(domain_get_assemblies, "il2cpp_domain_get_assemblies");
  LOAD(assembly_get_image, "il2cpp_assembly_get_image");
  LOAD(class_from_name, "il2cpp_class_from_name");
  LOAD(class_get_method, "il2cpp_class_get_method_from_name");
  LOAD(class_get_field_from_name, "il2cpp_class_get_field_from_name");
  LOAD(field_get_offset, "il2cpp_field_get_offset");
  LOAD(field_get_type, "il2cpp_field_get_type");
  LOAD(class_from_type, "il2cpp_class_from_type");
  LOAD(object_new, "il2cpp_object_new");
  LOAD(string_new, "il2cpp_string_new");
  LOAD(array_new, "il2cpp_array_new");
  LOAD(array_header_size, "il2cpp_array_object_header_size");
  LOAD(runtime_invoke, "il2cpp_runtime_invoke");
  LOAD(gchandle_new, "il2cpp_gchandle_new");
  LOAD(runtime_class_init, "il2cpp_runtime_class_init");
  LOAD(format_exception, "il2cpp_format_exception");
#undef LOAD
  rp_log(TAG, "reflection: api exports loaded ok=%d", good);
  if (good) {
    Dl_info info;
    rp_log(TAG, "reflection: resolving libil2cpp base");
    if (dladdr((void *)A.domain_get, &info)) g_lib_base = (uintptr_t)info.dli_fbase;
    if (!g_lib_base) { rp_log(TAG, "cannot resolve libil2cpp base"); good = 0; }
  }
  return good;
}

#define HF(dst, name) do { int _v = hk_field(hkd, name); (dst) = _v; if (!_v) ok = 0; } while (0)

int hk_reflect_resolve(void) {
  rp_log(TAG, "reflection: resolving runtime field offsets");
  int ok = 1;
  memset(&hkf, 0, sizeof(hkf));
  void *hkd = find_class("", "HKDualScreen");
  rp_log(TAG, "reflection: HKDualScreen=%p", hkd);
  void *pd = find_class("", "PlayerData");
  void *layout = find_class("", "HKLayout");
  if (!hkd || !pd || !layout) {
    rp_log(TAG, "reflection: required classes missing HKDualScreen=%p PlayerData=%p HKLayout=%p", hkd, pd, layout);
    return 0;
  }
  HF(hkf.charm_name_t, "charmNameT"); HF(hkf.charm_desc_t, "charmDescT");
  HF(hkf.cost_pip_root, "costPipRoot"); HF(hkf.comp_root, "compRoot");
  HF(hkf.pane_clone, "paneClone"); HF(hkf.tab, "tab"); HF(hkf.frame_root, "frameRoot");
  HF(hkf.frame_ref_ortho, "frameRefOrtho"); HF(hkf.slide_out, "slideOutClone");
  HF(hkf.slide_t, "slideT"); HF(hkf.slide_dir, "slideDir");
  HF(hkf.slide_start_cam, "slideStartCamPos"); HF(hkf.slide_cam_valid, "slideCamValid");
  HF(hkf.area_name_tmp, "areaNameTmp"); HF(hkf.area_name_t, "areaNameT");
  HF(hkf.stats_tmp, "statsTmp"); HF(hkf.stats_r, "statsR");
  HF(hkf.hud_fps_half_max, "hudFpsHalfMax"); HF(hkf.equip_row_root, "equipRowRoot");
  HF(hkf.equip_charm_srs, "equipCharmSRs"); HF(hkf.last_equip_stamp, "lastEquipStamp");
  HF(hkf.equip_row_n, "equipRowN"); HF(hkf.dlg_rs, "dlgRs"); HF(hkf.dlg_tmp, "dlgTmp");
  HF(hkf.dlg_rt, "dlgRt"); HF(hkf.dlg_name_clone, "dlgNameClone");
  HF(hkf.dlg_name_clone_tmps, "dlgNameCloneTmps"); HF(hkf.prompt_cam, "promptCam");
  HF(hkf.attr_cam, "attrCam"); HF(hkf.lore_dialogue_open, "loreDialogueOpen");
  HF(hkf.dlg_name_routed, "dlgNameRouted"); HF(hkf.last_tap_seq, "lastTapSeq");
  // Optional TMP layout metadata: m_textInfo on TMP_Text and lineCount on
  // TMP_TextInfo.  A missing/different layout safely leaves both at zero.
  void *tmp_text_class = find_class("TMProOld", "TMP_Text");
  void *tmp_info_class = find_class("TMProOld", "TMP_TextInfo");
  if (tmp_text_class && tmp_info_class) {
    hkf.tmp_text_info = hk_field(tmp_text_class, "m_textInfo");
    hkf.tmp_line_count = hk_field(tmp_info_class, "lineCount");
  }
  HF(hkf.sel, "sel");
  // `sel` is an inline value type.  Resolve its named members from its own
  // metadata and add the base offset once, so callers can still index self.
  hkf.sel_kind = hkf.sel_id = hkf.sel_other = 0;
  void *sel_field = A.class_get_field_from_name ? A.class_get_field_from_name(hkd, "sel") : NULL;
  void *sel_type = sel_field && A.field_get_type ? A.field_get_type(sel_field) : NULL;
  void *sel_class = sel_type && A.class_from_type ? A.class_from_type(sel_type) : NULL;
  if (sel_class) {
    // This Unity runtime reports the value-type member offset including the
    // 16-byte object header (8 -> 24).  `sel` is inline, so remove that header
    // once before adding the inline base.  Class fields above do not need it.
    int kind_rel = hk_field(sel_class, "kind");
    int charm_rel = hk_field(sel_class, "charmN");
    int key_rel = hk_field(sel_class, "invKey");
    const int value_header = 16;
    if (kind_rel > value_header) kind_rel -= value_header; else kind_rel = 0;
    if (charm_rel > value_header) charm_rel -= value_header; else charm_rel = 0;
    if (key_rel > value_header) key_rel -= value_header; else key_rel = 0;
    hkf.sel_kind = kind_rel ? hkf.sel + kind_rel : 0;
    hkf.sel_id = charm_rel ? hkf.sel + charm_rel : 0;
    hkf.sel_other = key_rel ? hkf.sel + key_rel : 0;
    if (!kind_rel || !charm_rel || !key_rel) ok = 0;
  } else {
    rp_log(TAG, "reflection: nested Selection metadata unavailable");
    ok = 0;
  }
  HF(hkf.ctrl_my_glyph, "ctrlMyGlyph");
  HF(hkf.ctrl_my_verb_t, "ctrlMyVerbT"); HF(hkf.ctrl_my_verb_tmp, "ctrlMyVerbTmp");
  HF(hkf.ctrl_td_t, "ctrlTdT");
  HF(hkf.ctrl_placed, "ctrlPlaced"); HF(hkf.ctrl_active, "ctrlActive");
  HF(hkf.tweaks_open, "tweaksOpen"); HF(hkf.gear_t, "gearT");
  HF(hkf.hud_gear_anchor, "hudGearAnchor"); HF(hkf.hud_gear_h, "hudGearH");
  HF(hkf.hud_gear_ok, "hudGearOk"); HF(hkf.tweaks_root, "tweaksRoot");
  HF(hkf.tweak_rows, "tweakRows"); HF(hkf.tw_val_rows, "twValRows");
  HF(hkf.tw_act_save_r, "twActSaveR"); HF(hkf.tw_act_load_r, "twActLoadR");
  HF(hkf.tw_act_del_r, "twActDelR"); HF(hkf.tw_sel, "twSel");
  HF(hkf.aux, "aux"); HF(hkf.cfg, "cfg");
  hkf.equipped_charms = hk_field(pd, "equippedCharms");
  hkf.layout_ctrl_gap = hk_field(layout, "compCtrlGap");
  hkf.layout_ctrl_band = hk_field(layout, "compCtrlBand");
  if (!hkf.equipped_charms || !hkf.layout_ctrl_gap) ok = 0;
  // Optional map-fit metadata.  Inline FitResult member offsets are recovered
  // the same way as Selection above.  These fields are additive and an older
  // or differently laid out game binary simply leaves that repair inactive.
  hkf.map_clone = hk_field(hkd, "mapClone");
  hkf.map_gm = hk_field(hkd, "mapGm");
  hkf.real_map_gm = hk_field(hkd, "realMapGm");
  hkf.map_fit_is_area = hk_field(hkd, "mapFitIsArea");
  void *gmap_cls = find_class("", "GameMap");
  if (gmap_cls) {
    hkf.gmap_gm = hk_field(gmap_cls, "gm");
    hkf.gmap_pd = hk_field(gmap_cls, "pd");
    hkf.gmap_hero = hk_field(gmap_cls, "hero");
    hkf.gmap_scene_w = hk_field(gmap_cls, "sceneWidth");
    hkf.gmap_scene_h = hk_field(gmap_cls, "sceneHeight");
    hkf.gmap_cur_scene = hk_field(gmap_cls, "currentScene");
    hkf.gmap_origin_x = hk_field(gmap_cls, "originOffsetX");
    hkf.gmap_origin_y = hk_field(gmap_cls, "originOffsetY");
    hkf.gmap_in_room = hk_field(gmap_cls, "inRoom");
    hkf.gmap_displaying_compass = hk_field(gmap_cls, "displayingCompass");
    hkf.gmap_compass_icon = hk_field(gmap_cls, "compassIcon");
    hkf.gmap_current_scene_pos = hk_field(gmap_cls, "currentScenePos");
    hkf.gmap_door_x = hk_field(gmap_cls, "doorX");
    hkf.gmap_door_y = hk_field(gmap_cls, "doorY");
    hkf.gmap_door_scene = hk_field(gmap_cls, "doorScene");
    hkf.gmap_door_map_zone = hk_field(gmap_cls, "doorMapZone");
    hkf.gmap_door_origin_x = hk_field(gmap_cls, "doorOriginOffsetX");
    hkf.gmap_door_origin_y = hk_field(gmap_cls, "doorOriginOffsetY");
    hkf.gmap_door_scene_w = hk_field(gmap_cls, "doorSceneWidth");
    hkf.gmap_door_scene_h = hk_field(gmap_cls, "doorSceneHeight");
  }
  void *gm_cls = find_class("", "GameManager");
  if (gm_cls) {
    hkf.gm_game_state = hk_field(gm_cls, "gameState");
    hkf.gm_scene_name = hk_field(gm_cls, "sceneName");
    hkf.gm_game_map = hk_field(gm_cls, "gameMap");
  }
  hkf.map_user_zoom = hk_field(hkd, "mapUserZoom");
  hkf.map_user_pan = hk_field(hkd, "mapUserPan");
  hkf.drag_last_n = hk_field(hkd, "dragLastN");
  hkf.drag_last_valid = hk_field(hkd, "dragLastValid");
  hkf.pinch_last_dist = hk_field(hkd, "pinchLastDist");
  hkf.reset_anim_t = hk_field(hkd, "resetAnimT");
  hkf.reset_start_zoom = hk_field(hkd, "resetStartZoom");
  hkf.reset_start_pan = hk_field(hkd, "resetStartPan");
  hkf.map_reset_r = hk_field(hkd, "mapResetR");
  hkf.layout_map_pinch = hk_field(layout, "compMapPinch");
  hkf.layout_tab_band = hk_field(layout, "compTabBandY");
  hkf.fit = hk_field(hkd, "fit");
  if (hkf.fit) {
    void *ff = A.class_get_field_from_name(hkd, "fit");
    void *ft = ff && A.field_get_type ? A.field_get_type(ff) : NULL;
    void *fc = ft && A.class_from_type ? A.class_from_type(ft) : NULL;
    if (fc) {
      int center_rel = hk_field(fc, "center");
      int ortho_rel = hk_field(fc, "ortho");
      int valid_rel = hk_field(fc, "valid");
      const int value_header = 16;
      // `center` is the first inline member, so its relative offset is zero.
      // Do not confuse that valid zero with a missing field: test the raw
      // metadata offsets before removing the value-type object header.
      hkf.fit_center = center_rel ? hkf.fit + (center_rel >= value_header ? center_rel - value_header : center_rel) : 0;
      hkf.fit_ortho = ortho_rel ? hkf.fit + (ortho_rel >= value_header ? ortho_rel - value_header : ortho_rel) : 0;
      hkf.fit_valid = valid_rel ? hkf.fit + (valid_rel >= value_header ? valid_rel - value_header : valid_rel) : 0;
    }
  }
  hkf.charm_clone_cache = hk_field(hkd, "charmCloneCache");
  hkf.inv_clone_cache = hk_field(hkd, "invCloneCache");
  void *bec = find_class("", "BuildEquippedCharms");
  if (bec) {
    hkf.bec_equipped_charms = hk_field(bec, "equippedCharms");
    hkf.bec_gameobject_list = hk_field(bec, "gameObjectList");
    hkf.bec_instance_list = hk_field(bec, "instanceList");
    hkf.bec_pd = hk_field(bec, "pd");
    hkf.bec_text_notches = hk_field(bec, "textNotches");
    hkf.bec_next_dot = hk_field(bec, "nextDot");
    hkf.bec_charms_folder = hk_field(bec, "charmsFolder");
    hkf.bec_gm = hk_field(bec, "gm");
    hkf.bec_charm_slots = hk_field(bec, "charmSlots");
    hkf.bec_charm_slots_filled = hk_field(bec, "charmSlotsFilled");
    hkf.bec_equipped_amount = hk_field(bec, "equippedAmount");
    hkf.bec_ui_items = hk_field(bec, "uiItems");
  }
  rp_log(TAG, "reflection: equipped row metadata class=%p caches=%d/%d lists=%d/%d/%d counters=%d/%d/%d",
         bec, hkf.charm_clone_cache, hkf.inv_clone_cache,
         hkf.bec_equipped_charms, hkf.bec_gameobject_list, hkf.bec_instance_list,
         hkf.bec_charm_slots, hkf.bec_charm_slots_filled, hkf.bec_equipped_amount);
  rp_log(TAG, "reflection: optional map/fit metadata clone=%d area=%d fit=%d/%d/%d/%d",
         hkf.map_clone, hkf.map_fit_is_area, hkf.fit, hkf.fit_center,
         hkf.fit_ortho, hkf.fit_valid);
  rp_log(TAG, "reflection: map pan metadata zoom=%d pan=%d lastN=%d lastValid=%d resetR=%d pinchCfg=%d bandCfg=%d resetState=%d/%d/%d/%d",
         hkf.map_user_zoom, hkf.map_user_pan, hkf.drag_last_n,
         hkf.drag_last_valid, hkf.map_reset_r, hkf.layout_map_pinch,
         hkf.layout_tab_band, hkf.pinch_last_dist, hkf.reset_anim_t,
         hkf.reset_start_zoom, hkf.reset_start_pan);
  rp_log(TAG, "reflection: offsets %s (HKDualScreen, PlayerData, HKLayout)", ok ? "ready" : "incomplete");
  rp_log(TAG, "reflection: dialogue TMP metadata textInfo=%d lineCount=%d",
         hkf.tmp_text_info, hkf.tmp_line_count);
  return ok;
}
