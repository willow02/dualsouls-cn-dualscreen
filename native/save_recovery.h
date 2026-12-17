#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Inspect <dir>/user1.dat … user4.dat for completed .new files left behind by
// a failed save publish. Returns number of slots recovered. Never deletes an
// original before it has been copied to a verified recovery archive.
int hkrpduo_recover_saves(const char *dir);
#ifdef __cplusplus
}
#endif
