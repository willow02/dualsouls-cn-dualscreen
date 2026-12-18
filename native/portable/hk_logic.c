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
