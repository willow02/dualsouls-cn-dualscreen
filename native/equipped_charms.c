// Keep the main-screen equipped-charm row synchronized with PlayerData.
//
// The native BuildCharmList rebuilds the row from PlayerData.equippedCharms.
// The dual-screen mod also creates detached Inventory/Charms panes, each with
// a cloned BuildEquippedCharms. A refresh issued to one of those clones cannot
// repair the original main-screen row. Remember the original component seen at
// the native method's entry and, after an equip change, verify that the native
// rebuild actually ran. If the original was missed, invoke it again on that
// original component only. Never send a refresh to a bottom-screen clone.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "frida-gum.h"
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "equipped_charms.h"

#define TAG "DualSoulsRP"
#define EQUIPPED_MAX_IDS 64
#define EQUIPPED_MAX_UNKNOWN 8

static void *g_equipped_hkd;
static void *g_equipped_build_this;
static void *g_equipped_native;
static void *g_equipped_unknown[EQUIPPED_MAX_UNKNOWN];
static int g_equipped_unknown_n;
static void *g_equipped_build_method;
static int g_equipped_method_failed;

static uint64_t g_equipped_last_sig;
static uint64_t g_equipped_applied_sig;
static uint64_t g_equipped_attempt_sig;
static int g_equipped_have_last;
static int g_equipped_applied_valid;
static int g_equipped_attempted;
static unsigned g_equipped_clock;
static unsigned g_equipped_change_clock;
static int g_equipped_retry_logs;
static int g_equipped_refresh_count;
static void *g_equipped_comp_root;
static int g_equipped_session_logs;

static int equipped_list_count(void *list, int elem_size, void **out_arr) {
  if (out_arr) *out_arr = NULL;
  if (!list) return -1;
  if (elem_size != 4 && elem_size != 8) return -1;
  void *arr = *(void **)((char *)list + 0x10);
  int count = *(int *)((char *)list + 0x18);
  if (count < 0 || count > 100000) return -1;
  // An empty Unity List may have a null backing array. A non-empty list may not.
  if (!arr && count != 0) return -1;
  if (out_arr) *out_arr = arr;
  return count;
}

// Read the live game state (not the main component's possibly stale snapshot).
static int equipped_player_ids(int *ids, int capacity) {
  if (!hkf.equipped_charms) return -1;
  static void *get_instance_fn;
  if (!get_instance_fn) {
    void *klass = find_class("", "PlayerData");
    if (klass) get_instance_fn = A.class_get_method(klass, "get_instance", 0);
  }
  if (!get_instance_fn) return -1;
  void *exc = NULL;
  void *pd = A.runtime_invoke(get_instance_fn, NULL, NULL, &exc);
  if (exc || !pd) return -1;
  void *list = *(void **)((char *)pd + hkf.equipped_charms);
  void *arr = NULL;
  int count = equipped_list_count(list, 4, &arr);
  if (count < 0 || !ids || capacity <= 0) return count;
  const int base = (int)A.array_header_size();
  if (count > capacity) return -1;
  for (int i = 0; i < count; ++i) ids[i] = *(int *)((char *)arr + base + (size_t)i * 4);
  return count;
}

static uint64_t equipped_ids_signature(const int *ids, int count) {
  uint64_t h = UINT64_C(1469598103934665603);
  h ^= (uint64_t)(unsigned)count; h *= UINT64_C(1099511628211);
  for (int i = 0; i < count; ++i) {
    h ^= (uint64_t)(unsigned)ids[i]; h *= UINT64_C(1099511628211);
  }
  return h;
}

static int equipped_signature(uint64_t *signature) {
  int ids[EQUIPPED_MAX_IDS];
  int count = equipped_player_ids(ids, EQUIPPED_MAX_IDS);
  if (count < 0) return 0;
  *signature = equipped_ids_signature(ids, count);
  return 1;
}

static int component_is_bottom_clone(void *component) {
  if (!component) return -1;
  if (!g_equipped_comp_root) return -1;
  void *root = g_equipped_comp_root;
  void *tr = component_transform(component);
  if (!root || !tr) return -1;
  return transform_is_within(tr, root);
}

// The method is valid only for the current session's original component.  A
// destroyed component, or one rooted under the bottom-screen clone root, must
// never be used as a reflection target.
static int equipped_native_target_valid(void) {
  if (!g_equipped_native || !g_equipped_comp_root) return 0;
  void *tr = component_transform(g_equipped_native);
  if (!tr) return 0;
  return !transform_is_within(tr, g_equipped_comp_root);
}

static void equipped_charms_reset_session(void) {
  g_equipped_native = NULL;
  g_equipped_build_this = NULL;
  memset(g_equipped_unknown, 0, sizeof(g_equipped_unknown));
  g_equipped_unknown_n = 0;
  g_equipped_last_sig = 0;
  g_equipped_applied_sig = 0;
  g_equipped_attempt_sig = 0;
  g_equipped_have_last = 0;
  g_equipped_applied_valid = 0;
  g_equipped_attempted = 0;
  g_equipped_clock = 0;
  g_equipped_change_clock = 0;
  g_equipped_refresh_count = 0;
}

// Check the row the original game actually displays, not merely whether its
// native method returned. Diagnostic_object_name returns "(null)" for an
// unnamed object, so recognize numeric charm names explicitly and ignore the
// harmless trailing "Next Dot" placeholder.
static int equipped_ui_matches(void *component, uint64_t expected) {
  if (!component || !hkf.bec_instance_list) return 0;
  void *list = *(void **)((char *)component + hkf.bec_instance_list);
  void *arr = NULL;
  int n = equipped_list_count(list, 8, &arr);
  if (n < 0 || n > EQUIPPED_MAX_IDS + 1) return 0;
  int ids[EQUIPPED_MAX_IDS];
  if (n == 0) return equipped_ids_signature(ids, 0) == expected;
  if (!arr) return 0;
  const int base = (int)A.array_header_size();
  int count = 0;
  for (int i = 0; i < n; ++i) {
    void *go = *(void **)((char *)arr + base + (size_t)i * 8);
    char *name = go ? diagnostic_object_name(go) : NULL;
    if (!name) return 0;
    if (strcmp(name, "Next Dot") == 0) { g_free(name); continue; }
    int value = 0;
    const char *p = name;
    while (*p >= '0' && *p <= '9' && value < 100000) value = value * 10 + (*p++ - '0');
    int numeric = p != name && *p == '\0' && value > 0;
    g_free(name);
    if (!numeric || count >= EQUIPPED_MAX_IDS) return 0;
    ids[count++] = value;
  }
  // count == 0 is valid: with every charm unequipped, instanceList contains
  // only the trailing "Next Dot" placeholder (or may be empty).  Its canonical
  // all-zero signature must match a live PlayerData.equippedCharms.Count == 0.
  return equipped_ids_signature(ids, count) == expected;
}

void equipped_charms_observe(void *hkd) {
  if (!hkd || !hkf.comp_root) return;
  void *root = *(void **)((char *)hkd + hkf.comp_root);

  // HKDualScreen and its companion hierarchy are recreated when the player
  // leaves a save.  Invalidate every pointer/signature from the old session
  // before classifying new callers or trusting a cached native component.
  if (g_equipped_hkd && (hkd != g_equipped_hkd || root != g_equipped_comp_root)) {
    equipped_charms_reset_session();
    if (g_equipped_session_logs < 12) {
      ++g_equipped_session_logs;
      rp_log(TAG, "equipped row: session changed; reset main-row tracking");
    }
  }
  g_equipped_hkd = hkd;
  g_equipped_comp_root = root;
  if (!root) return;

  // The very first native rebuild can happen before PollTouch has supplied the
  // HKDualScreen instance. Classify those early callers once the root is known.
  if (g_equipped_unknown_n) {
    for (int i = 0; i < g_equipped_unknown_n; ++i) {
      void *component = g_equipped_unknown[i];
      if (component && component_is_bottom_clone(component) == 0) {
        if (!g_equipped_native) rp_log(TAG, "equipped row: tracking main original %p", component);
        g_equipped_native = component;
      }
    }
    g_equipped_unknown_n = 0;
  }

  uint64_t signature = 0;
  if (!equipped_signature(&signature)) return;
  unsigned now = ++g_equipped_clock;
  if (!g_equipped_have_last) {
    g_equipped_have_last = 1;
    g_equipped_last_sig = signature;
    g_equipped_change_clock = now;
    return;
  }
  if (signature != g_equipped_last_sig) {
    g_equipped_last_sig = signature;
    g_equipped_change_clock = now;
    g_equipped_attempted = 0;
  }

  // Trust the native call only while both its input snapshot AND the original
  // component's actual row agree with live PlayerData. The former catches a
  // missed call; the latter catches a native build that returned without
  // refreshing the visible icons (the reported failure).
  if (g_equipped_applied_valid && g_equipped_applied_sig == signature &&
      equipped_ui_matches(g_equipped_native, signature)) return;
  if (!g_equipped_native || now - g_equipped_change_clock < 3) return;
  if (g_equipped_attempted && g_equipped_attempt_sig == signature) return;
  if (!equipped_native_target_valid()) {
    rp_log(TAG, "equipped row: discarded invalid/stale main-original target");
    g_equipped_native = NULL;
    g_equipped_applied_valid = 0;
    g_equipped_attempted = 0;
    return;
  }

  if (!g_equipped_build_method && !g_equipped_method_failed) {
    void *klass = find_class("", "BuildEquippedCharms");
    if (klass) g_equipped_build_method = A.class_get_method(klass, "BuildCharmList", 0);
    if (!g_equipped_build_method) g_equipped_method_failed = 1;
  }
  if (!g_equipped_build_method) return;

  g_equipped_attempted = 1;
  g_equipped_attempt_sig = signature;
  ++g_equipped_refresh_count;
  if (g_equipped_retry_logs < 12) {
    ++g_equipped_retry_logs;
    rp_log(TAG, "equipped row: native refresh missed; main-original rebuild #%d requested", g_equipped_refresh_count);
  }
  void *exc = NULL;
  // A successful rebuild records its new signature through build_leave.
  // If the visible row still disagrees, attempted/signature stops a timer loop.
  A.runtime_invoke(g_equipped_build_method, g_equipped_native, NULL, &exc);
  if (exc) {
    rp_log(TAG, "equipped row: main-original rebuild raised an exception");
  }
}

void equipped_charms_build_enter(void *component) {
  if (!component) return;
  g_equipped_build_this = component;
  int clone = component_is_bottom_clone(component);
  if (clone == 0) {
    g_equipped_native = component;
  } else if (clone < 0 && !g_equipped_native) {
    // HKDualScreen is not observed yet during the very first call. Keep the
    // candidate, but classify it by transform before ever invoking it.
    int known = 0;
    for (int i = 0; i < g_equipped_unknown_n; ++i)
      if (g_equipped_unknown[i] == component) known = 1;
    if (!known && g_equipped_unknown_n < EQUIPPED_MAX_UNKNOWN)
      g_equipped_unknown[g_equipped_unknown_n++] = component;
  }
}

void equipped_charms_build_leave(void) {
  void *component = g_equipped_build_this;
  g_equipped_build_this = NULL;
  if (!component || component != g_equipped_native) return;
  uint64_t signature = 0;
  if (equipped_signature(&signature)) {
    g_equipped_applied_sig = signature;
    g_equipped_applied_valid = 1;
  }
}

void equipped_charms_update_notches_enter(void *component) {
  // UpdateNotches is an empty native method in this game build. Notches and
  // icons are rebuilt by BuildCharmList; no separate refresh call is needed.
  (void)component;
}
