#ifndef HK_HUD_TUTORIAL_FIX_H
#define HK_HUD_TUTORIAL_FIX_H
#include "frida-gum.h"

// Tutorial fade gate: renderer roots are evaluated recursively by the game.
void hud_tutorial_any_renderer_enter(void *root);
void hud_tutorial_any_renderer_leave(void);
void hud_tutorial_alpha_enter(void *renderer);
void hud_tutorial_alpha_leave(GumInvocationContext *ic);

// Companion HUD repairs (run after PositionHudStrip returns).
void hud_tutorial_reanchor_gear(void *self);
void hud_tutorial_align_area_title(void *self);
#endif
