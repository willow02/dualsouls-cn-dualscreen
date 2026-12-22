#include "hk_logic.h"
#define HK_ABS(x) ((x) < 0.0 ? -(x) : (x))
static int finite_d(double v) { return __builtin_isfinite(v); }

int hk_charm_for_sorted_row(const int *ids, size_t count, size_t row, int *charm_id) {
  if (!ids || !charm_id || count == 0 || row >= count) return 0;
  size_t before = 0;
  for (size_t i = 0; i < count; ++i) {
    if (i == row) continue;
    if (ids[i] < ids[row] || (ids[i] == ids[row] && i < row)) ++before;
  }
  if (before != row) return 0;
  *charm_id = ids[row];
  return 1;
}

int hk_charm_sort_ascending(int *ids, size_t count) {
  if (!ids && count) return 0;
  for (size_t i = 1; i < count; ++i) {
    int v = ids[i];
    size_t j = i;
    while (j > 0 && ids[j - 1] > v) { ids[j] = ids[j - 1]; --j; }
    ids[j] = v;
  }
  return 1;
}

int hk_world_to_norm(double world_x, double world_y, double cam_x, double cam_y,
                     double half_w, double half_h, double *nx, double *ny) {
  if (!nx || !ny || !(half_w > 0.0) || !(half_h > 0.0)) return 0;
  if (!finite_d(world_x) || !finite_d(world_y) || !finite_d(cam_x) ||
      !finite_d(cam_y) || !finite_d(half_w) || !finite_d(half_h)) return 0;
  double x = 0.5 + (world_x - cam_x) / (2.0 * half_w);
  double y = 0.5 - (world_y - cam_y) / (2.0 * half_h);
  if (!finite_d(x) || !finite_d(y)) return 0;
  *nx = x; *ny = y;
  return 1;
}

int hk_menu_target_from_bounds(const double bounds[6], const double cam[2],
                              double half_w, double half_h,
                              double y_min, double y_max,
                              double *nx, double *ny) {
  if (!bounds || !cam || !nx || !ny) return 0;
  if (!(bounds[3] > 0.0) || !(bounds[4] > 0.0)) return 0;
  for (int i = 0; i < 6; ++i) if (!finite_d(bounds[i])) return 0;
  if (!hk_world_to_norm(bounds[0], bounds[1], cam[0], cam[1], half_w, half_h, nx, ny)) return 0;
  return *ny >= y_min && *ny <= y_max;
}

double hk_dialogue_shift_x(double rect_x, double measured_cx, double frame_x,
                           double bias, double min_shift, double max_shift) {
  if (!finite_d(rect_x) || !finite_d(measured_cx) || !finite_d(frame_x) ||
      !finite_d(bias) || !(min_shift >= 0.0) || !finite_d(min_shift) ||
      !(max_shift >= min_shift) || !finite_d(max_shift)) return 0.0;
  double shift = frame_x + bias - (rect_x + measured_cx);
  if (HK_ABS(shift) > max_shift) return 0.0;
  // Small residuals are normal measured-text centring error.  Tiny shifts are
  // applied too: dropping them would leave the one-line advance bias visible.
  if (HK_ABS(shift) < min_shift && HK_ABS(shift) < 1e-12) return 0.0;
  return shift;
}

int hk_ctrl_vertical_center_shift(double verb_min_y, double verb_max_y,
                                  double glyph_min_y, double glyph_max_y,
                                  double *shift_y) {
  if (!shift_y || !finite_d(verb_min_y) || !finite_d(verb_max_y) ||
      !finite_d(glyph_min_y) || !finite_d(glyph_max_y))
    return 0;
  // Reject stale/empty renderer bounds: there is no real glyph to align.
  if (!(verb_max_y > verb_min_y) || !(glyph_max_y > glyph_min_y)) return 0;
  double verb_centre = 0.5 * (verb_min_y + verb_max_y);
  double glyph_centre = 0.5 * (glyph_min_y + glyph_max_y);
  double dy = glyph_centre - verb_centre;
  if (!finite_d(verb_centre) || !finite_d(glyph_centre) || !finite_d(dy))
    return 0;
  *shift_y = dy;
  return 1;
}

int hk_ctrl_desc_top_limit(double verb_bottom_y, double glyph_bottom_y,
                           double gap, double *top_limit) {
  if (!top_limit || !finite_d(verb_bottom_y) || !finite_d(glyph_bottom_y) ||
      !finite_d(gap) || gap < 0.0)
    return 0;
  double bottom = verb_bottom_y < glyph_bottom_y ? verb_bottom_y : glyph_bottom_y;
  double limit = bottom - gap;
  if (!finite_d(limit)) return 0;
  *top_limit = limit;
  return 1;
}

int hk_detail_desc_shift_y(double title_min_y, double title_max_y,
                           double desc_min_y, double desc_max_y,
                           double band, double max_abs_shift, double *shift_y) {
  if (!shift_y || !finite_d(title_min_y) || !finite_d(title_max_y) ||
      !finite_d(desc_min_y) || !finite_d(desc_max_y) || !finite_d(band) ||
      !finite_d(max_abs_shift) || !(max_abs_shift > 0.0)) return 0;
  // Empty or stale TMP bounds are not a basis for moving live UI.
  if (!(title_max_y > title_min_y) || !(desc_max_y > desc_min_y)) return 0;
  // Match Mathf.Max(0.2f, cfg.compCtrlBand * 0.5f) in PullDescUnderName.
  double gap = band * 0.5;
  if (gap < 0.2) gap = 0.2;
  double shift = (title_min_y - gap) - desc_max_y;
  if (!finite_d(gap) || !finite_d(shift) || HK_ABS(shift) > max_abs_shift)
    return 0;
  *shift_y = shift;
  return 1;
}

int hk_charm_detail_shifts(const double title_box[4], const double desc_box[4],
                           double anchor_left, double anchor_top,
                           double height_ratio, double max_abs_shift,
                           double *title_dx, double *title_dy,
                           double *desc_dx, double *desc_dy) {
  if (!title_box || !desc_box || !title_dx || !title_dy || !desc_dx || !desc_dy)
    return 0;
  for (int i = 0; i < 4; ++i)
    if (!finite_d(title_box[i]) || !finite_d(desc_box[i])) return 0;
  if (!finite_d(anchor_left) || !finite_d(anchor_top) ||
      !finite_d(height_ratio) || !finite_d(max_abs_shift) ||
      !(height_ratio > 0.0) || !(max_abs_shift > 0.0)) return 0;
  // A zero, inverted, or stale TMP box is never a basis for moving live UI.
  if (!(title_box[2] > title_box[0]) || !(title_box[3] > title_box[1]) ||
      !(desc_box[2] > desc_box[0]) || !(desc_box[3] > desc_box[1])) return 0;

  const double title_h = title_box[3] - title_box[1];
  const double desc_top = anchor_top - height_ratio * title_h;
  const double ndx = anchor_left - title_box[0];
  const double ndy = anchor_top - title_box[3];
  const double ddx = anchor_left - desc_box[0];
  const double ddy = desc_top - desc_box[3];
  if (!finite_d(title_h) || !finite_d(desc_top) || !finite_d(ndx) ||
      !finite_d(ndy) || !finite_d(ddx) || !finite_d(ddy)) return 0;
  if (HK_ABS(ndx) > max_abs_shift || HK_ABS(ndy) > max_abs_shift ||
      HK_ABS(ddx) > max_abs_shift || HK_ABS(ddy) > max_abs_shift) return 0;
  *title_dx = ndx; *title_dy = ndy;
  *desc_dx = ddx; *desc_dy = ddy;
  return 1;
}

static int map_pan_limit_axis(double content_half, double view_half,
                              double visible_fraction, double *limit) {
  if (!(content_half > 0.0) || !(view_half > 0.0) ||
      !finite_d(content_half) || !finite_d(view_half)) return 0;
  if (content_half < view_half) {
    // The whole content fits inside the viewport.  At displacement d the
    // overlap is view+content-d, so requiring fraction f of the smaller
    // (content) box gives d = view+content-2*f*content.
    double v = view_half + content_half * (1.0 - 2.0 * visible_fraction);
    if (!(v >= 0.0) || !finite_d(v)) return 0;
    *limit = v;
  } else {
    // The viewport is the smaller box.  Require at least f of its height or
    // width to overlap the content: d = content+view-2*f*view.
    double v = content_half + view_half * (1.0 - 2.0 * visible_fraction);
    if (!(v >= 0.0) || !finite_d(v)) return 0;
    *limit = v;
  }
  return 1;
}

int hk_map_pan_limits(double content_half_w, double content_half_h,
                      double view_half_w, double view_half_h,
                      double visible_fraction,
                      double *max_pan_x, double *max_pan_y) {
  if (!max_pan_x || !max_pan_y || !finite_d(visible_fraction) ||
      !(visible_fraction >= 0.0) || !(visible_fraction <= 1.0)) return 0;
  double lx = 0.0, ly = 0.0;
  if (!map_pan_limit_axis(content_half_w, view_half_w, visible_fraction, &lx) ||
      !map_pan_limit_axis(content_half_h, view_half_h, visible_fraction, &ly))
    return 0;
  *max_pan_x = lx;
  *max_pan_y = ly;
  return 1;
}

int hk_map_clamp_pan(double pan_x, double pan_y,
                     double max_pan_x, double max_pan_y,
                     double *out_x, double *out_y) {
  if (!out_x || !out_y || !finite_d(pan_x) || !finite_d(pan_y) ||
      !finite_d(max_pan_x) || !finite_d(max_pan_y) ||
      max_pan_x < 0.0 || max_pan_y < 0.0) return 0;
  double x = pan_x;
  double y = pan_y;
  if (x > max_pan_x) x = max_pan_x;
  if (x < -max_pan_x) x = -max_pan_x;
  if (y > max_pan_y) y = max_pan_y;
  if (y < -max_pan_y) y = -max_pan_y;
  *out_x = x;
  *out_y = y;
  return 1;
}

int hk_map_room_values_usable(const double values[HK_MAP_ROOM_VALUE_COUNT]) {
  if (!values) return 0;
  for (int i = 0; i < HK_MAP_ROOM_VALUE_COUNT; ++i) if (!finite_d(values[i])) return 0;
  if (!(values[2] > 0.01) || !(values[3] > 0.01)) return 0;
  if (!(values[4] == 0.0 || values[4] == 1.0)) return 0;
  // Door geometry is ignored by the normal overworld position path.  If a
  // caller supplies it, require a complete positive rectangle rather than
  // copying half a room across the clone.
  const int has_door = values[5] != 0.0 || values[6] != 0.0 ||
                       values[7] != 0.0 || values[8] != 0.0 ||
                       values[9] != 0.0 || values[10] != 0.0;
  if (has_door && (!(values[9] > 0.01) || !(values[10] > 0.01))) return 0;
  return 1;
}

static int map_room_values_differ(const double a[HK_MAP_ROOM_VALUE_COUNT],
                                  const double b[HK_MAP_ROOM_VALUE_COUNT]) {
  for (int i = 0; i < HK_MAP_ROOM_VALUE_COUNT; ++i) if (a[i] != b[i]) return 1;
  return 0;
}

int hk_map_room_sync_action(const double clone[HK_MAP_ROOM_VALUE_COUNT],
                            const double live[HK_MAP_ROOM_VALUE_COUNT],
                            int refs_changed, int scene_changed, int door_changed,
                            int bad_clone_scene,
                            int settled, int live_usable, int clone_usable) {
  if (!settled) return 0;
  if (!live_usable) return HK_MAP_SYNC_FALLBACK;
  if (!clone || !live) return 0;
  if (refs_changed || scene_changed || door_changed || bad_clone_scene ||
      !clone_usable ||
      map_room_values_differ(clone, live)) return HK_MAP_SYNC_LIVE;
  return 0;
}
