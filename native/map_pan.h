#ifndef HK_MAP_PAN_H
#define HK_MAP_PAN_H

#include <jni.h>

// The map's own MapPinchTick applies a 1.01x drag gate, and its camera pass
// clamps pan using a bound that is zero at 1x.  These hooks keep the original
// gesture state machine (pinch anchor, reset glide, page/area resets) while
// letting single-finger drags use it at 1x and widening only the pan clamp to
// the measured visible map bounds.
void map_pan_set_vm(JavaVM *vm);
void map_pan_before_pinch(void *self);
void map_pan_after_pinch(void *self);
void map_pan_before_camera(void *self);
void map_pan_after_camera(void *self);

#endif
