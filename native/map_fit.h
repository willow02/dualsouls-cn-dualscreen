#ifndef HK_MAP_FIT_H
#define HK_MAP_FIT_H

// The bottom map's full-prefab fit uses renderer extents even for rooms that
// are not drawn.  Some areas therefore centre around invisible geometry and
// clip the map that is actually visible.  Refit from the managed
// TryMapBounds(active, enabled renderers) result after each MapFrameTick.
void map_fit_after_frame_tick(void *self, void *frame_center_ref);

// Install a Gum replacement which protects only the mirror GameMap from its
// destructive LevelReady reset. Calls on the real component reach the original.
int map_fit_install_level_ready_hook(GumInterceptor *interceptor, uintptr_t addr);

#endif
