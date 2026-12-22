#ifndef HK_PORTABLE_LOGIC_H
#define HK_PORTABLE_LOGIC_H

#include <stddef.h>

// Platform-independent geometry and list logic.  No JNI, Android headers, or
// IL2CPP calls here, so these functions run both in the phone and in host tests.
int hk_charm_for_sorted_row(const int *ids, size_t count, size_t row, int *charm_id);
int hk_charm_sort_ascending(int *ids, size_t count);

// Convert a renderer centre (world coordinates) to normalised bottom-screen
// coordinates.  half_w/half_h are the live orthographic half extents; half_w
// already includes camera.aspect.  The y axis points down in screen space.
int hk_world_to_norm(double world_x, double world_y, double cam_x, double cam_y,
                     double half_w, double half_h, double *nx, double *ny);

// Produce a tap target centred on an actual renderer when it lies within the
// visible normalised band.  No fixed row ids or item counts participate.
int hk_menu_target_from_bounds(const double bounds[6], const double cam[2],
                              double half_w, double half_h,
                              double y_min, double y_max,
                              double *nx, double *ny);

// Move a centred one-line text rect so the measured text centre lands on the
// ornament axis.  bias is the trailing-advance correction for an unwrapped
// line (zero for wrapped text).  Returns the signed world-space shift.
double hk_dialogue_shift_x(double rect_x, double measured_cx, double frame_x,
                           double bias, double min_shift, double max_shift);

// Control-prompt layout.  The verb and the button glyph have independent
// anchors; align their measured world-space vertical centres, then use the
// lower of their real bottoms as the upper limit for the description text.
int hk_ctrl_vertical_center_shift(double verb_min_y, double verb_max_y,
                                  double glyph_min_y, double glyph_max_y,
                                  double *shift_y);
int hk_ctrl_desc_top_limit(double verb_bottom_y, double glyph_bottom_y,
                           double gap, double *top_limit);

// Inventory items without a control prompt also share Text Name / Text Desc.
// Their title and description are measured from actual TMP glyph bounds.  A
// description must start below the title, using the same live layout band as
// the upstream control-prompt path (with its 0.2 world-unit minimum gap).
// Returns the signed world-space Y shift to apply to the description; zero is
// valid and means it is already placed correctly (idempotent re-measurement).
int hk_detail_desc_shift_y(double title_min_y, double title_max_y,
                           double desc_min_y, double desc_max_y,
                           double band, double max_abs_shift, double *shift_y);

// Bottom-screen charm details are displayed as a header (name + inline cost
// pips) followed by a separate description Text.  Each box is
// {min_x, min_y, max_x, max_y} in live world units, with +Y up.  Put the
// measured title box at the stable title anchor and derive the description's
// top from that title's *measured* height.  This deliberately does not trust
// the description's raw pivot: upstream can compute it from a stale renderer
// box.  Returns all four signed shifts, or zero if the bounds are unusable.
int hk_charm_detail_shifts(const double title_box[4], const double desc_box[4],
                           double anchor_left, double anchor_top,
                           double height_ratio, double max_abs_shift,
                           double *title_dx, double *title_dy,
                           double *desc_dx, double *desc_dy);

// Bottom-screen map pan.  content_half_w/h are the visible map's measured
// world-space half extents; view_half_w/h are the live orthographic half
// extents (width includes aspect).  The allowed centre displacement covers
// any normal overflow of the map past the viewport plus an overscroll margin.
// At the limit exactly `visible_fraction` of the smaller of map/viewport
// remains visible.  visible_fraction is in [0,1]; 0.5 is the production value.
// No area id, room, item or pixel coordinate participates.
int hk_map_pan_limits(double content_half_w, double content_half_h,
                      double view_half_w, double view_half_h,
                      double visible_fraction,
                      double *max_pan_x, double *max_pan_y);

// Clamp a pan vector independently per axis.  Non-finite input or non-finite
// / negative limits are rejected (returns 0 and leaves outputs untouched).
// The operation is idempotent and maps a value onto [-limit,+limit].
int hk_map_clamp_pan(double pan_x, double pan_y,
                     double max_pan_x, double max_pan_y,
                     double *out_x, double *out_y);

// GameMap room/compass mirroring.  A map is only usable once both tilemap
// dimensions are finite and positive.  The 11 values are the input geometry
// and room state only: origin x/y, width/height, in-room flag (0/1), door x/y,
// door origin x/y, and door width/height.  currentScenePos is deliberately not
// an input: PositionCompass computes it on the clone and a real map that has
// not been opened holds (0,0,0), so comparing or copying it would turn a
// steady state into a 60 Hz mirror/position loop.
// Return a bitmask: bit 0 = copy the settled live map's input state to the
// clone and position it once; bit 1 = no live geometry exists, so only then may
// the clone run its own LevelReady fallback.  Unsettled frames, invalid
// sources, and an identical clone never request either operation.
#define HK_MAP_ROOM_VALUE_COUNT 11
#define HK_MAP_SYNC_LIVE     1
#define HK_MAP_SYNC_FALLBACK 2
int hk_map_room_values_usable(const double values[HK_MAP_ROOM_VALUE_COUNT]);
int hk_map_room_sync_action(const double clone[HK_MAP_ROOM_VALUE_COUNT],
                            const double live[HK_MAP_ROOM_VALUE_COUNT],
                            int refs_changed, int scene_changed, int door_changed,
                            int bad_clone_scene,
                            int settled, int live_usable, int clone_usable);

#endif
