// Bottom-screen charm details, equipped-row hit selection and inventory prompt.
#include <android/log.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "rp_log.h"
#include "il2cpp_reflect.h"
#include "zh_l10n.h"
#include "portable/hk_logic.h"
#include "charm_item_fix.h"
#define TAG "DualSoulsRP"
static int tmp_tight_world_bounds(void *text, void *tr, float mn[3], float mx[3]) {
  float b[6] = {0};
  if (!text || !tr || !tmp_text_tight_bounds(text, b)) return 0;
  float lo[3] = { b[0] - b[3], b[1] - b[4], b[2] - b[5] };
  float hi[3] = { b[0] + b[3], b[1] + b[4], b[2] + b[5] };
  float a[3] = {0}, c[3] = {0};
  if (!transform_point(tr, lo, a) || !transform_point(tr, hi, c)) return 0;
  mn[0] = fminf(a[0], c[0]); mn[1] = fminf(a[1], c[1]); mn[2] = fminf(a[2], c[2]);
  mx[0] = fmaxf(a[0], c[0]); mx[1] = fmaxf(a[1], c[1]); mx[2] = fmaxf(a[2], c[2]);
  return 1;
}

// Bottom-screen TMP.Renderer.bounds reports a zero-extent box for the cloned
// charm details.  The upstream layout consequently anchors their transforms at
// the local pivot, far outside the screen.  Re-anchor the real glyph bounds
// (TMP.TextBounds transformed to world space) at the intended top-left, and
// apply the same original correction to the charm-cost pips container.
// This remains idempotent when upstream lays out the pane again.
static void *g_cfix_tn, *g_cfix_dt, *g_cfix_pips;
static int g_cfix_pip_charm, g_cfix_pip_count;
static float g_cfix_pip_targets[8][3];
static int g_cfix_valid;
static float g_cfix_name_left, g_cfix_name_top, g_cfix_desc_left, g_cfix_desc_top;
static float g_cfix_shift_x, g_cfix_shift_y;
static float g_cfix_last_np[3], g_cfix_last_dp[3], g_cfix_pip_base[3];

void charm_item_repair_details(void *self) {
  if (!self) return;
  int tab = *(int *)((char *)self + hkf.tab);
  int sel_kind = *(int *)((char *)self + hkf.sel_kind);

  if (tab == 2 && sel_kind == 1 && *(int *)((char *)self + hkf.sel_id) > 0) {
    void *nt = *(void **)((char *)self + hkf.charm_name_t);
    void *dt = *(void **)((char *)self + hkf.charm_desc_t);
    void *pips = *(void **)((char *)self + hkf.cost_pip_root);
    if (nt && dt && zh_l10n_seen_tmp_name() && zh_l10n_seen_tmp_desc() &&
        component_transform(zh_l10n_seen_tmp_name()) == nt &&
        component_transform(zh_l10n_seen_tmp_desc()) == dt) {
      float np[3] = {0}, dp[3] = {0}, nmin[3], nmax[3], dmin[3], dmax[3];
      if (transform_world_position(nt, np) && transform_world_position(dt, dp) &&
          tmp_tight_world_bounds(zh_l10n_seen_tmp_name(), nt, nmin, nmax) &&
          tmp_tight_world_bounds(zh_l10n_seen_tmp_desc(), dt, dmin, dmax)) {
        int applied = g_cfix_valid && g_cfix_tn == nt && g_cfix_dt == dt &&
          fabsf(np[0] - g_cfix_last_np[0]) < 0.002f &&
          fabsf(np[1] - g_cfix_last_np[1]) < 0.002f &&
          fabsf(dp[0] - g_cfix_last_dp[0]) < 0.002f &&
          fabsf(dp[1] - g_cfix_last_dp[1]) < 0.002f;
        if (!applied) {
          g_cfix_tn = nt; g_cfix_dt = dt;
          g_cfix_name_left = np[0]; g_cfix_name_top = np[1];
          g_cfix_desc_left = dp[0]; g_cfix_desc_top = dp[1];
          g_cfix_shift_x = g_cfix_name_left - nmin[0];
          g_cfix_shift_y = g_cfix_name_top - nmax[1];
        }
        float ndx = g_cfix_name_left - nmin[0];
        float ndy = g_cfix_name_top - nmax[1];
        float ddx = g_cfix_desc_left - dmin[0];
        float ddy = g_cfix_desc_top - dmax[1];
        float nnew[3] = { np[0] + ndx, np[1] + ndy, np[2] };
        float dnew[3] = { dp[0] + ddx, dp[1] + ddy, dp[2] };
        transform_set_world_position(nt, nnew);
        transform_set_world_position(dt, dnew);
        memcpy(g_cfix_last_np, nnew, sizeof(nnew));
        memcpy(g_cfix_last_dp, dnew, sizeof(dnew));
        g_cfix_valid = 1;
        if (pips) {
          float pp[3] = {0};
          if (transform_world_position(pips, pp)) {
            const int charm_id = *(int *)((char *)self + hkf.sel_id);
            if (g_cfix_pips != pips) {
              g_cfix_pips = pips;
              memcpy(g_cfix_pip_base, pp, sizeof(pp));
              g_cfix_pip_charm = -1;
            }
            float ptarget[3] = { g_cfix_pip_base[0] + g_cfix_shift_x,
                                 g_cfix_pip_base[1] + g_cfix_shift_y,
                                 g_cfix_pip_base[2] };
            const int new_selection = g_cfix_pip_charm != charm_id || g_cfix_pip_count == 0;
            if (new_selection) {
              g_cfix_pip_count = transform_child_count(pips);
              if (g_cfix_pip_count < 0) g_cfix_pip_count = 0;
              if (g_cfix_pip_count > 8) g_cfix_pip_count = 8;
              // Upstream laid these children out against the uncorrected name.
              // The whole-container shift is the correction it missed; apply
              // that to every child's own world position as well.
              for (int i = 0; i < g_cfix_pip_count; ++i) {
                memset(g_cfix_pip_targets[i], 0, sizeof(g_cfix_pip_targets[i]));
                void *pt = transform_get_child(pips, i);
                if (pt && transform_world_position(pt, g_cfix_pip_targets[i])) {
                  g_cfix_pip_targets[i][0] += g_cfix_shift_x;
                  g_cfix_pip_targets[i][1] += g_cfix_shift_y;
                }
              }
              g_cfix_pip_charm = charm_id;
            }
            transform_set_world_position(pips, ptarget);
            // LayoutCharmsRedesign cached its inline positions before our glyph
            // correction. Its second pass can therefore put the pips back at
            // the old, off-screen name bounds. Re-assert each child's world
            // position from the first, correctly-laid-out frame of this charm.
            for (int i = 0; i < g_cfix_pip_count; ++i) {
              void *pt = transform_get_child(pips, i);
              if (pt && g_cfix_pip_targets[i][0] != 0.0f)
                transform_set_world_position(pt, g_cfix_pip_targets[i]);
            }
          }
        }
      }
    }
    return;
  }
  g_cfix_valid = 0;
  g_cfix_tn = g_cfix_dt = NULL;
  g_cfix_pip_charm = -1;
  g_cfix_pip_count = 0;

  // The upstream inventory control prompt used zero-extent Renderer bounds
  // for the TMP name.  Keep its glyph and verb placement, but move the
  // description below their real rendered bottom when they would overlap.
  if (tab == 1 && sel_kind == 0 &&
      *(unsigned char *)((char *)self + hkf.ctrl_active) &&
      *(unsigned char *)((char *)self + hkf.ctrl_placed)) {
    void *tdt = *(void **)((char *)self + hkf.ctrl_td_t);
    void *glyph = *(void **)((char *)self + hkf.ctrl_my_glyph);
    void *cfgobj = *(void **)((char *)self + hkf.cfg);
    if (tdt && glyph && cfgobj && zh_l10n_seen_tmp_desc() &&
        component_transform(zh_l10n_seen_tmp_desc()) == tdt) {
      float dp[3] = {0}, dmin[3], dmax[3], gb[6] = {0};
      if (transform_world_position(tdt, dp) &&
          tmp_tight_world_bounds(zh_l10n_seen_tmp_desc(), tdt, dmin, dmax) &&
          renderer_world_bounds(glyph, gb)) {
        float gap = ((float *)((char *)cfgobj + hkf.layout_ctrl_gap))[0];
        float desired_top = gb[1] - gb[4] - gap;
        if (dmax[1] > desired_top + 0.002f) {
          float dnew[3] = { dp[0], dp[1] + desired_top - dmax[1], dp[2] };
          transform_set_world_position(tdt, dnew);
        }
      }
    }
  }
}

// The equipped-charm row is deliberately drawn on frameRoot on every tab, so
// PollItemTap does not see it when it scans paneClone for charm backboards.
// The renderers are kept in ascending charm-number order by
// UpdateEquipCharmRow.  Map the tapped row slot back to that number through
// PlayerData.equippedCharms and reuse the normal charm-detail population path.
int equipped_charm_id_for_row(int row) {
  // Resolve PlayerData.equippedCharms and its List layout through reflection.
  // No fixed charm total or 40-element stack buffer: length is data-driven.
  static void *get_instance_fn;
  if (row < 0 || !hkf.equipped_charms || !A.array_header_size) return 0;
  if (!get_instance_fn) {
    void *pd_class = find_class("", "PlayerData");
    if (pd_class) get_instance_fn = A.class_get_method(pd_class, "get_instance", 0);
  }
  if (!get_instance_fn) return 0;
  void *exc = NULL;
  void *pd = A.runtime_invoke(get_instance_fn, NULL, NULL, &exc);
  if (exc || !pd) return 0;
  void *list = *(void **)((char *)pd + hkf.equipped_charms);
  if (!list) return 0;
  void *arr = *(void **)((char *)list + 0x10);
  int count = *(int *)((char *)list + 0x18);
  if (!arr || count <= 0 || count > 1000000) return 0;
  int *ids = (int *)malloc((size_t)count * sizeof(int));
  if (!ids) return 0;
  const int base = (int)A.array_header_size();
  for (int i = 0; i < count; ++i) ids[i] = *(int *)((char *)arr + base + (size_t)i * 4);
  hk_charm_sort_ascending(ids, (size_t)count);
  int id = 0, found = hk_charm_for_sorted_row(ids, (size_t)count, (size_t)row, &id);
  free(ids);
  return found ? id : 0;
}

void charm_item_accept_equipped_tap(void *self, float nx, float ny) {
  if (!self || nx < 0.0f || nx > 1.0f || ny < 0.0f || ny > 1.0f) return;
  if (*(int *)((char *)self + hkf.tab) != 2) return; // only the Charms tab
  int row_count = *(int *)((char *)self + hkf.equip_row_n);
  void *list = *(void **)((char *)self + hkf.equip_charm_srs); // List<SpriteRenderer>
  void *cam = *(void **)((char *)self + HKD_ATTR_CAMERA);
  if (row_count <= 0 || row_count > 11 || !list || !cam) return;
  void *arr = *(void **)((char *)list + 0x10);
  int count = *(int *)((char *)list + 0x18);
  if (!arr || count < row_count) return;
  float cp[3] = {0}, s = 0.0f, asp = 0.0f;
  if (!transform_world_position(component_transform(cam), cp) ||
      !camera_orthographic_size(cam, &s) || s <= 0.01f ||
      !camera_aspect(cam, &asp) || asp <= 0.01f) return;
  float halfH = s, halfW = s * asp;
  float wx = cp[0] + (nx - 0.5f) * 2.0f * halfW;
  float wy = cp[1] + (0.5f - ny) * 2.0f * halfH;
  const int base = (int)A.array_header_size();
  int match = -1;
  float best = 1e30f;
  for (int i = 0; i < row_count; ++i) {
    void *sr = *(void **)((char *)arr + base + i * 8);
    float b[6] = {0};
    if (!sr || !renderer_world_bounds(sr, b)) continue;
    // A small world-space margin makes the small top-strip icons comfortable
    // to tap without reaching the title or the tab band.
    float pad = fmaxf(0.022f * s, 0.04f);
    float dx = wx - b[0], dy = wy - b[1];
    if (fabsf(dx) > b[3] + pad || fabsf(dy) > b[4] + pad) continue;
    float dist = dx * dx + dy * dy;
    if (dist < best) { best = dist; match = i; }
  }
  if (match < 0) return;
  int charm_id = equipped_charm_id_for_row(match);
  if (charm_id <= 0) return;
  void *pane = *(void **)((char *)self + hkf.pane_clone);
  if (!pane) return;
  // Use the real equipped-row SpriteRenderer's transform for the selection
  // cursor.  The normal charm detail path will display that icon at top-right.
  void *sr = *(void **)((char *)arr + base + match * 8);
  void *tr = component_transform(sr);
  if (!tr) return;
  *(void **)((char *)self + hkf.sel) = tr;
  *(int *)((char *)self + hkf.sel_kind) = 1;
  *(int *)((char *)self + hkf.sel_id) = charm_id;
  *(void **)((char *)self + hkf.sel_other) = NULL;
  static void *populate_fn;
  if (!populate_fn) {
    void *klass = find_class("", "HKDualScreen");
    if (klass) populate_fn = A.class_get_method(klass, "PopulateCharmDetail", 1);
  }
  if (!populate_fn) return;
  void *args[1] = { pane };
  void *exc = NULL;
  A.runtime_invoke(populate_fn, self, args, &exc);
  if (exc) { rp_log(TAG, "equipped charm detail invoke raised"); return; }
  charm_item_repair_details(self);
  rp_log(TAG, "equipped charm icon tapped: row=%d charm=%d nx=%.4f ny=%.4f", match, charm_id, nx, ny);
}
