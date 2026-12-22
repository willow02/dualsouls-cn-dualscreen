#ifndef HK_IL2CPP_REFLECT_H
#define HK_IL2CPP_REFLECT_H

// Shared IL2CPP ABI access and runtime field discovery for the 1.0.3 ARM64 build.
// No HKDualScreen, PlayerData or HKLayout member offset is compiled into the
// patched modules: they are recovered from the game's own IL2CPP metadata.
#include <stddef.h>
#include <stdint.h>

typedef void* (*domain_get_t)(void);
typedef void* (*domain_get_assemblies_t)(void*, size_t*);
typedef void* (*assembly_get_image_t)(void*);
typedef void* (*class_from_name_t)(void*, const char*, const char*);
typedef void* (*class_get_method_t)(void*, const char*, int);
typedef void* (*class_get_field_from_name_t)(void*, const char*);
typedef size_t (*field_get_offset_t)(void*);
typedef void* (*field_get_type_t)(void*);
typedef void* (*class_from_type_t)(void*);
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
  class_get_field_from_name_t class_get_field_from_name;
  field_get_offset_t field_get_offset;
  field_get_type_t field_get_type;
  class_from_type_t class_from_type;
  object_new_t object_new;
  string_new_t string_new;
  array_new_t array_new;
  array_header_size_t array_header_size;
  runtime_invoke_t runtime_invoke;
  gchandle_new_t gchandle_new;
  runtime_class_init_t runtime_class_init;
  format_exception_t format_exception;
} Il2CppApi;
extern Il2CppApi A;
extern uintptr_t g_lib_base;

// Discovered instance-field offsets.  Zero means the metadata lookup failed;
// every consumer rejects a missing offset before dereferencing an object.
typedef struct {
  int charm_name_t, charm_desc_t, cost_pip_root;
  int comp_root, pane_clone, tab, frame_root, frame_ref_ortho;
  int slide_out, slide_t, slide_dir, slide_start_cam, slide_cam_valid;
  int area_name_tmp, area_name_t;
  int stats_tmp, stats_r, hud_fps_half_max, equip_row_root, equip_charm_srs,
      last_equip_stamp, equip_row_n;
  int dlg_rs, dlg_tmp, dlg_rt, dlg_name_clone, dlg_name_clone_tmps,
      prompt_cam, attr_cam, lore_dialogue_open, dlg_name_routed;
  // Optional TMP layout metadata for dialogue wrapping detection.  Both
  // offsets are reflected from the runtime; zero disables only that hint.
  int tmp_text_info, tmp_line_count;
  int last_tap_seq, sel, sel_kind, sel_id, sel_other;
  int ctrl_my_glyph, ctrl_my_verb_t, ctrl_my_verb_tmp;
  int ctrl_td_t, ctrl_placed, ctrl_active;
  int tweaks_open, gear_t, hud_gear_anchor, hud_gear_h, hud_gear_ok;
  int tweaks_root, tweak_rows, tw_val_rows;
  int tw_act_save_r, tw_act_load_r, tw_act_del_r, tw_sel;
  int aux, cfg;
  int equipped_charms, layout_ctrl_gap, layout_ctrl_band;
  // Map framing and charm typography are optional: a metadata miss disables
  // only that repair and never the localization/equipment features.
  int map_clone, map_gm, map_fit_is_area, fit, fit_center, fit_ortho, fit_valid;
  int real_map_gm;
  int gmap_gm, gmap_pd, gmap_hero, gmap_scene_w, gmap_scene_h, gmap_cur_scene;
  int gmap_origin_x, gmap_origin_y, gmap_in_room, gmap_compass_icon;
  int gmap_displaying_compass, gmap_current_scene_pos;
  int gmap_door_x, gmap_door_y, gmap_door_scene, gmap_door_map_zone;
  int gmap_door_origin_x, gmap_door_origin_y, gmap_door_scene_w, gmap_door_scene_h;
  int gm_game_state, gm_scene_name, gm_game_map;
  // Live map pan metadata.  Vector2 members are inline (two contiguous
  // floats); the bookmark below records the offset of the first component.
  // Missing metadata disables only the 1x drag bridge and wider clamp.
  int map_user_zoom, map_user_pan, drag_last_n, drag_last_valid;
  int pinch_last_dist, reset_anim_t, reset_start_zoom, reset_start_pan;
  int map_reset_r, layout_map_pinch, layout_tab_band;
  // Runtime ownership and BuildEquippedCharms metadata for the main-screen
  // bench refresh fix.  Never numeric guesses: each offset comes from hk_field.
  int charm_clone_cache, inv_clone_cache;
  int bec_equipped_charms, bec_gameobject_list, bec_instance_list, bec_pd,
      bec_text_notches, bec_next_dot, bec_charms_folder, bec_gm,
      bec_charm_slots, bec_charm_slots_filled, bec_equipped_amount,
      bec_ui_items;
} HkFieldOffsets;
extern HkFieldOffsets hkf;

// These aliases keep the geometry code readable while all values remain
// resolved at runtime.  (The names are historic, not constant addresses.)
#define HKD_ATTR_CAMERA       (hkf.attr_cam)
#define HKD_FRAME_ROOT        (hkf.frame_root)
#define HKD_STATS_RENDERER    (hkf.stats_r)
#define HKD_FPS_HALF_MAX      (hkf.hud_fps_half_max)
#define HKD_TWEAKS_OPEN       (hkf.tweaks_open)
#define HKD_GEAR_TRANSFORM    (hkf.gear_t)
#define HKD_GEAR_ANCHOR       (hkf.hud_gear_anchor)
#define HKD_GEAR_HEIGHT       (hkf.hud_gear_h)
#define HKD_GEAR_ANCHOR_OK    (hkf.hud_gear_ok)
#define HKD_SLIDE_OUT         (hkf.slide_out)
#define HKD_SLIDE_T           (hkf.slide_t)
#define HKD_SLIDE_DIR         (hkf.slide_dir)
#define HKD_SLIDE_START_CAM   (hkf.slide_start_cam)
#define HKD_SLIDE_CAM_VALID   (hkf.slide_cam_valid)
#define HKD_DLG_RENDERERS     (hkf.dlg_rs)
#define HKD_DLG_TMP           (hkf.dlg_tmp)
#define HKD_DLG_RECT          (hkf.dlg_rt)
#define HKD_DLG_NAME_CLONE    (hkf.dlg_name_clone)
#define HKD_DLG_NAME_TMPS     (hkf.dlg_name_clone_tmps)
#define HKD_PROMPT_CAMERA     (hkf.prompt_cam)
#define HKD_DLG_NAME_ROUTED   (hkf.dlg_name_routed)
#define HKD_DLG_OPEN          (hkf.lore_dialogue_open)

int hk_reflect_load(void);
int hk_reflect_resolve(void);
int hk_field(void *klass, const char *name);

void log_exception(const char *where, void *ex);
void *find_class(const char *ns, const char *name);
char *managed_to_utf8(void *str);
char *diagnostic_object_name(void *obj);
void *component_transform(void *component);
void *gameobject_transform(void *game_object);
int transform_world_position(void *tr, float out[3]);
int transform_set_world_position(void *tr, const float pos[3]);
int transform_point(void *tr, const float point[3], float out[3]);
int transform_child_count(void *tr);
void *transform_get_child(void *tr, int index);
int transform_is_within(void *tr, void *ancestor);
int renderer_world_bounds(void *renderer, float out[6]);
int renderer_enabled(void *renderer);
int tmp_text_set_alpha(void *text, float alpha);
int camera_orthographic_size(void *camera, float *out);
int camera_aspect(void *camera, float *out);
int transform_vec3_get(void *tr, const char *method_name, void **cache, float out[3]);
int tmp_preferred_width(void *text, float *out);
int tmp_text_bounds(void *text, float out[6]);
int tmp_text_tight_bounds(void *text, float out[6]);
int tmp_text_line_count(void *text);
void *new_managed_string(const char *utf8);

#endif
