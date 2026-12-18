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

#endif
