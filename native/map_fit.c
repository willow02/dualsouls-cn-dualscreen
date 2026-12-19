#include <math.h>
#include <stdint.h>
#include "il2cpp_reflect.h"
#include "rp_log.h"
#include "map_fit.h"

#define TAG "DualSoulsRP"

// This is deliberately a bounded post-layout correction, not a replacement of
// the game's map controller.  The managed fallback walks the live scene using
// each enabled Renderer.bounds (and skips navigation markers/TMP), which is
// exactly the geometry the user can see.  Pinch/pan still operate on the same
// FitResult fields afterwards.  No area id, room name or screen pixel is used.
void map_fit_after_frame_tick(void *self, void *frame_center) {
  if (!self || !hkf.map_clone || !hkf.fit || !hkf.fit_center ||
      !hkf.fit_ortho || !hkf.fit_valid || !hkf.map_fit_is_area) return;
  int tab = *(int *)((char *)self + hkf.tab);
  // COMP_MAP is 0 (COMP_INV is 1, COMP_CHARM is 2) in HKDualScreen.
  if (tab != 0) return;
  if (!*(unsigned char *)((char *)self + hkf.map_fit_is_area)) return;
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
  void *args[3] = { map_clone, center, &fit_ortho };
  void *exc = NULL;
  void *boxed = A.runtime_invoke(try_map_bounds, self, args, &exc);
  if (exc || !boxed || !*(unsigned char *)((char *)boxed + 16)) return;
  if (!isfinite(center[0]) || !isfinite(center[1]) ||
      !isfinite(center[2]) || !isfinite(fit_ortho) || fit_ortho < 0.5f)
    return;

  float *old_center = (float *)((char *)self + hkf.fit_center);
  float *old_ortho = (float *)((char *)self + hkf.fit_ortho);
  static int logs;
  if (logs < 8 && (fabsf(*old_ortho - fit_ortho) > 0.01f ||
                   fabsf(old_center[0] - center[0]) > 0.01f ||
                   fabsf(old_center[1] - center[1]) > 0.01f)) {
    ++logs;
    rp_log(TAG, "map fit: visible bounds center=(%.4f,%.4f) ortho=%.4f replaces area fit center=(%.4f,%.4f) ortho=%.4f",
           center[0], center[1], fit_ortho, old_center[0], old_center[1], *old_ortho);
  }
  old_center[0] = center[0];
  old_center[1] = center[1];
  old_center[2] = center[2];
  *old_ortho = fit_ortho;
  *(unsigned char *)((char *)self + hkf.fit_valid) = 1;
  // Stay on the area-fit camera branch: it alone applies the live pinch zoom
  // (mapUserZoom) and pan (mapUserPan).  The only corrected inputs are the fit
  // centre/ortho above and the caller's frameCenter, so pinch/pan keep working
  // on top of the visible-bounds fit.
  // MapFrameTick had already copied the old fit.center into this ref argument.
  // Update the caller's Vector3 as well as the persistent FitResult.
  if (frame_center) {
    float *dst = (float *)frame_center;
    dst[0] = center[0]; dst[1] = center[1]; dst[2] = center[2];
  }
}
