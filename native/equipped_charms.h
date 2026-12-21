#ifndef HK_EQUIPPED_CHARMS_H
#define HK_EQUIPPED_CHARMS_H

// Keeps the main screen's original BuildEquippedCharms row in step with
// PlayerData. The detached bottom-screen pane has its own clone and is never
// selected as the refresh target.
void equipped_charms_observe(void *hkd);
void equipped_charms_build_enter(void *component);
void equipped_charms_build_leave(void);
void equipped_charms_update_notches_enter(void *component);

#endif
