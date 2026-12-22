// Keep the main-screen equipped-charm row synchronized with PlayerData.
//
// BuildCharmList rebuilds the row from PlayerData.equippedCharms. The dual-
// screen mod also creates detached panes, each with a cloned BuildEquippedCharms;
// refreshing one of those cannot repair the original main-screen row. Track the
// original by hierarchy identity, verify both its image list and its enabled
// icon objects, and if a native refresh ran with stale data or missed the
// change, rebuild that original after pointing it at the live PlayerData.
// It also retires old icon objects first: this deferred rebuild runs while the
// menu stays open, outside the menu's normal clone cleanup window.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "frida-gum.h"
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "equipped_charms.h"

#define TAG "DualSoulsRP"
#define EQUIPPED_MAX_IDS 64
#define EQUIPPED_MAX_UNKNOWN 32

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

static void *equipped_player_instance(void) {
  static void *get_instance_fn;
  if (!get_instance_fn) {
    void *klass = find_class("", "PlayerData");
    if (klass) get_instance_fn = A.class_get_method(klass, "get_instance", 0);
  }
  if (!get_instance_fn) return NULL;
  void *exc = NULL;
  void *pd = A.runtime_invoke(get_instance_fn, NULL, NULL, &exc);
  return (exc || !pd) ? NULL : pd;
}

// Read the live game state (not the main component's possibly stale snapshot).
static int equipped_player_ids(int *ids, int capacity) {
  if (!hkf.equipped_charms) return -1;
  void *pd = equipped_player_instance();
  if (!pd) return -1;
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

static int component_is_bottom_clone(void *component);

static void *equipped_game_object_from_component(void *component) {
  static void *method;
  if (!component) return NULL;
  if (!method) {
    void *klass = find_class("UnityEngine", "Component");
    if (klass) method = A.class_get_method(klass, "get_gameObject", 0);
  }
  if (!method) return NULL;
  void *exc = NULL;
  void *go = A.runtime_invoke(method, component, NULL, &exc);
  return exc ? NULL : go;
}

static int equipped_game_object_active(void *go) {
  static void *method;
  if (!go) return 0;
  if (!method) {
    void *klass = find_class("UnityEngine", "GameObject");
    if (klass) method = A.class_get_method(klass, "get_activeSelf", 0);
  }
  if (!method) return 0;
  void *exc = NULL;
  void *box = A.runtime_invoke(method, go, NULL, &exc);
  return !exc && box && (*(unsigned char *)((char *)box + 16) != 0);
}

static void equipped_game_object_set_active(void *go, int active) {
  static void *method;
  if (!go) return;
  if (!method) {
    void *klass = find_class("UnityEngine", "GameObject");
    if (klass) method = A.class_get_method(klass, "SetActive", 1);
  }
  if (!method) return;
  unsigned char value = active ? 1 : 0;
  void *args[1] = {&value};
  void *exc = NULL;
  A.runtime_invoke(method, go, args, &exc);
}

static void equipped_destroy_game_object(void *go) {
  static void *method;
  if (!go) return;
  if (!method) {
    void *klass = find_class("UnityEngine", "Object");
    if (klass) method = A.class_get_method(klass, "Destroy", 1);
  }
  if (!method) return;
  void *args[1] = {go};
  void *exc = NULL;
  A.runtime_invoke(method, NULL, args, &exc);
}

// BuildCharmList instantiates a fresh set of icons and replaces instanceList,
// but it does not remove the previous clones. The normal menu lifetime removes
// them outside this method. A timed fallback runs while the menu stays open,
// so retire every icon clone ourselves before rebuilding; otherwise old icons
// remain visible at their former positions even though instanceList is right.
static int equipped_retire_previous_icons(void *component) {
  if (!component || !hkf.bec_charms_folder) return 0;
  void *folder = *(void **)((char *)component + hkf.bec_charms_folder);
  void *tr = folder ? gameobject_transform(folder) : NULL;
  int n = tr ? transform_child_count(tr) : -1;
  int retired = 0;
  for (int i = n - 1; i >= 0; --i) {
    void *child = transform_get_child(tr, i);
    void *go = equipped_game_object_from_component(child);
    if (!go) continue;
    // Hide immediately so the old icons cannot coexist with the replacement
    // set during this frame; Destroy performs the actual native cleanup.
    equipped_game_object_set_active(go, 0);
    equipped_destroy_game_object(go);
    ++retired;
  }
  return retired;
}

// Verify the objects that are actually enabled in the live main-screen icon
// folder, rather than trusting instanceList bookkeeping alone.
static int equipped_visible_matches(void *component, uint64_t expected) {
  if (!component || !hkf.bec_charms_folder) return 0;
  void *folder = *(void **)((char *)component + hkf.bec_charms_folder);
  void *tr = folder ? gameobject_transform(folder) : NULL;
  int n = tr ? transform_child_count(tr) : -1;
  if (n < 0 || n > EQUIPPED_MAX_IDS) return 0;
  int ids[EQUIPPED_MAX_IDS];
  int count = 0;
  for (int i = 0; i < n; ++i) {
    void *child = transform_get_child(tr, i);
    void *go = equipped_game_object_from_component(child);
    if (!go || !equipped_game_object_active(go)) continue;
    char *name = diagnostic_object_name(go);
    if (!name) return 0;
    int value = 0;
    const char *p = name;
    while (*p >= '0' && *p <= '9' && value < 100000) value = value * 10 + (*p++ - '0');
    int numeric = p != name && *p == '\0' && value > 0;
    g_free(name);
    if (!numeric || count >= EQUIPPED_MAX_IDS) return 0;
    ids[count++] = value;
  }
  return equipped_ids_signature(ids, count) == expected;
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
  // Keep early callers captured before HKDualScreen was first observed.  The
  // original row can be built while a new save/session is still being set up;
  // throwing that candidate away here leaves g_equipped_native NULL forever,
  // because the game has no reason to rebuild the original row again.  Each
  // candidate is revalidated against the new compRoot below before use.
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

static int equipped_is_live_main_original(void *component) {
  if (!component) return 0;
  int clone = component_is_bottom_clone(component);
  if (clone != 0) return 0;
  char *name = diagnostic_object_name(component);
  int is_named = name && strcmp(name, "Equipped Charms") == 0;
  g_free(name);
  return is_named;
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
      if (equipped_is_live_main_original(component)) {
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
  if (g_equipped_applied_valid && g_equipped_applied_sig == signature) {
    int ui_ok = equipped_ui_matches(g_equipped_native, signature) &&
                equipped_visible_matches(g_equipped_native, signature);
    if (ui_ok) return;
  }
  if (!g_equipped_native) {
    if (g_equipped_retry_logs < 12) {
      ++g_equipped_retry_logs;
      rp_log(TAG, "equipped row: no main-original target yet (unknown=%d)", g_equipped_unknown_n);
    }
    return;
  }
  if (now - g_equipped_change_clock < 3) return;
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
  // BuildCharmList caches the PlayerData singleton in its private pd field and
  // only assigns it when null. Restoring a Mod snapshot replaces that singleton;
  // the long-lived original component would otherwise keep rebuilding from the
  // previous save's PlayerData. Point it at the live instance before calling.
  if (hkf.bec_pd) {
    void *live_pd = equipped_player_instance();
    void *cached_pd = *(void **)((char *)g_equipped_native + hkf.bec_pd);
    if (live_pd && cached_pd != live_pd) {
      rp_log(TAG, "equipped row: retarget cached PlayerData %p -> %p", cached_pd, live_pd);
      *(void **)((char *)g_equipped_native + hkf.bec_pd) = live_pd;
    }
  }
  int retired = equipped_retire_previous_icons(g_equipped_native);
  if (retired) {
    rp_log(TAG, "equipped row: retired %d stale main-screen icon object(s)", retired);
  }
  // A successful rebuild records its new signature through build_leave.
  // If the visible row still disagrees, attempted/signature stops a timer loop.
  A.runtime_invoke(g_equipped_build_method, g_equipped_native, NULL, &exc);
  uint64_t built = 0;
  if (!exc && equipped_signature(&built) && built == signature &&
      equipped_ui_matches(g_equipped_native, signature) &&
      equipped_visible_matches(g_equipped_native, signature)) {
    // runtime_invoke does not run our enter/leave hooks, so commit the result
    // here after checking both the component's list and the enabled icon set.
    g_equipped_applied_sig = signature;
    g_equipped_applied_valid = 1;
  }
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
    g_equipped_applied_valid = equipped_ui_matches(component, signature);
  }
}

void equipped_charms_update_notches_enter(void *component) {
  // UpdateNotches is an empty native method in this game build. Notches and
  // icons are rebuilt by BuildCharmList; no separate refresh call is needed.
  (void)component;
}
