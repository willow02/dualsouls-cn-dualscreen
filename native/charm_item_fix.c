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
static int g_cfix_pip_valid[8];
static int g_cfix_valid;
static float g_cfix_name_left, g_cfix_name_top;
static float g_cfix_shift_x, g_cfix_shift_y;
static float g_cfix_pip_base[3];
static int g_ctrl_align_logs;
static float g_ctrl_logged_gb[6];
static int g_ctrl_has_logged_gb;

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
        // The detail band is a property of the live layout, not of an item.
        // Upstream's Renderer.bounds estimate can be stale for the first frame
        // of a selection (long descriptions and wider names expose this), so a
        // new raw pivot must not overwrite anchors already measured on this
        // same cloned pair.  Keep those anchors while switching charms; only
        // a new pane/pair establishes them.  The residual below is still
        // recomputed from every selection's freshly measured tight glyph box.
        if (!g_cfix_valid || g_cfix_tn != nt || g_cfix_dt != dt) {
          g_cfix_tn = nt; g_cfix_dt = dt;
          g_cfix_name_left = np[0]; g_cfix_name_top = np[1];
        }
        // Text Name is the stable anchor.  Its raw pivot is the shared
        // nameLeftX/nameY target set by LayoutCharmsRedesign.  Text Desc's
        // raw pivot is computed from a separate Renderer.bounds read that can
        // still contain the previous charm's box, so it is NOT a valid shared
        // left edge or top.  Derive both from the measured title instead:
        // same left edge, with the description's measured top box below the
        // title's.  The upstream 9pt name / 6.5pt description baselines are
        // separated by pitch * compCharmsNameDY; expressed through the live
        // TMP box this is 1.15625 * title height.  Basing it on that height
        // keeps the spacing scale-aware and independent of the item, text
        // length, or screen pixels.
        const double title_box[4] = {nmin[0], nmin[1], nmax[0], nmax[1]};
        const double desc_box[4] = {dmin[0], dmin[1], dmax[0], dmax[1]};
        double ndx_d = 0, ndy_d = 0, ddx_d = 0, ddy_d = 0;
        if (!hk_charm_detail_shifts(title_box, desc_box,
                                    g_cfix_name_left, g_cfix_name_top,
                                    1.15625, 16.0,
                                    &ndx_d, &ndy_d, &ddx_d, &ddy_d)) {
          rp_log(TAG, "charm detail layout: rejecting implausible TMP boxes");
          return;
        }
        const float ndx = (float)ndx_d;
        const float ndy = (float)ndy_d;
        const float ddx = (float)ddx_d;
        const float ddy = (float)ddy_d;
        g_cfix_shift_x = ndx;
        g_cfix_shift_y = ndy;
        float nnew[3] = { np[0] + ndx, np[1] + ndy, np[2] };
        float dnew[3] = { dp[0] + ddx, dp[1] + ddy, dp[2] };
        transform_set_world_position(nt, nnew);
        transform_set_world_position(dt, dnew);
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
                g_cfix_pip_valid[i] = 0;
                void *pt = transform_get_child(pips, i);
                if (pt && transform_world_position(pt, g_cfix_pip_targets[i])) {
                  g_cfix_pip_targets[i][0] += g_cfix_shift_x;
                  g_cfix_pip_targets[i][1] += g_cfix_shift_y;
                  g_cfix_pip_valid[i] = 1;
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
              if (pt && g_cfix_pip_valid[i])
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
  g_cfix_pips = NULL;
  g_cfix_pip_charm = -1;
  g_cfix_pip_count = 0;
  memset(g_cfix_pip_base, 0, sizeof(g_cfix_pip_base));
  memset(g_cfix_pip_targets, 0, sizeof(g_cfix_pip_targets));
  memset(g_cfix_pip_valid, 0, sizeof(g_cfix_pip_valid));

  // Items without a prompt never populate the upstream ctrlT* measurements.
  // Its Renderer.bounds fallback therefore leaves the cloned description at
  // the wrong height (visible on the city crest).  The localization recorder
  // also sees the native menu's identically named TMPs, so first prove that
  // BOTH observed components live under our own pane clone.  The native charm
  // menu deliberately puts its illustration between title and description;
  // treating its TMPs as bottom-screen details would pull that description up
  // over the illustration.  An unverifiable hierarchy is never modified.
  // Re-measure every frame: switching between prompted and unprompted items
  // must neither retain a correction nor feed back into the next layout.
  if (tab == 1 && !*(unsigned char *)((char *)self + hkf.ctrl_active)) {
    void *name_tmp = zh_l10n_seen_tmp_name();
    void *desc_tmp = zh_l10n_seen_tmp_desc();
    void *name_tr = name_tmp ? component_transform(name_tmp) : NULL;
    void *desc_tr = desc_tmp ? component_transform(desc_tmp) : NULL;
    void *pane_go = *(void **)((char *)self + hkf.pane_clone);
    void *pane_tr = pane_go ? gameobject_transform(pane_go) : NULL;
    void *cfgobj = *(void **)((char *)self + hkf.cfg);
    float nmin[3], nmax[3], dmin[3], dmax[3], dp[3] = {0};
    if (name_tr && desc_tr && pane_tr &&
        transform_is_within(name_tr, pane_tr) &&
        transform_is_within(desc_tr, pane_tr) &&
        cfgobj && hkf.layout_ctrl_band &&
        transform_world_position(desc_tr, dp) &&
        tmp_tight_world_bounds(name_tmp, name_tr, nmin, nmax) &&
        tmp_tight_world_bounds(desc_tmp, desc_tr, dmin, dmax)) {
      double shift_y = 0.0;
      const double band = *(float *)((char *)cfgobj + hkf.layout_ctrl_band);
      // A generous sanity guard: real layout corrections are a few world
      // units, while stale data can be off by millions or not finite at all.
      if (hk_detail_desc_shift_y((double)nmin[1], (double)nmax[1],
                                 (double)dmin[1], (double)dmax[1],
                                 band, 16.0, &shift_y)) {
        // The bounds arrive as float-backed Vector3 components.  After the
        // layout settles, re-reading them can leave a sub-millipixel residual
        // that cannot change the rounded world position; do not churn it.
        if (fabs(shift_y) < 0.002) shift_y = 0.0;
        float moved = (float)((double)dp[1] + shift_y);
        if (isfinite(moved) &&
            (shift_y == 0.0 ||
             transform_set_world_position(desc_tr, (float[3]){dp[0], moved, dp[2]}))) {
          static int placement_logs;
          if (shift_y != 0.0 && placement_logs < 8) {
            placement_logs++;
            rp_log(TAG, "unhinted detail: measured titleBottom=%.5f descTop=%.5f -> shiftY=%.5f band=%.5f",
                   nmin[1], dmax[1], shift_y, band);
          }
        }
      }
    }
  }

  // The upstream inventory control prompt used zero-extent Renderer bounds
  // for the cloned TMP verb.  Measure the real glyph and verb bounds, centre
  // them vertically, and then keep the description below the lower of their
  // real rendered bottoms.
  if (tab == 1 &&
      *(unsigned char *)((char *)self + hkf.ctrl_active) &&
      *(unsigned char *)((char *)self + hkf.ctrl_placed)) {
    void *tdt = *(void **)((char *)self + hkf.ctrl_td_t);
    void *glyph = *(void **)((char *)self + hkf.ctrl_my_glyph);
    void *verb_tmp = *(void **)((char *)self + hkf.ctrl_my_verb_tmp);
    void *verb_t = *(void **)((char *)self + hkf.ctrl_my_verb_t);
    void *cfgobj = *(void **)((char *)self + hkf.cfg);
    if (tdt && glyph && cfgobj && zh_l10n_seen_tmp_desc() &&
        component_transform(zh_l10n_seen_tmp_desc()) == tdt) {
      float dp[3] = {0}, dmin[3], dmax[3], gb[6] = {0}, vmin[3], vmax[3];
      if (transform_world_position(tdt, dp) &&
          tmp_tight_world_bounds(zh_l10n_seen_tmp_desc(), tdt, dmin, dmax) &&
          renderer_world_bounds(glyph, gb)) {
        float gap = ((float *)((char *)cfgobj + hkf.layout_ctrl_gap))[0];
        int glyph_valid = gb[4] > 0.0f;
        int verb_aligned = 0;
        double shift_y = 0.0;
        float glyph_bottom = gb[1] - gb[4];
        int verb_pair = glyph_valid && verb_tmp && verb_t &&
                        component_transform(verb_tmp) == verb_t;
        if (!g_ctrl_has_logged_gb || memcmp(g_ctrl_logged_gb, gb, sizeof(gb)) != 0) {
          memcpy(g_ctrl_logged_gb, gb, sizeof(gb));
          g_ctrl_has_logged_gb = 1;
          g_ctrl_align_logs = 0;
        }
        if (glyph_valid && verb_tmp && verb_t &&
            verb_pair &&
            tmp_tight_world_bounds(verb_tmp, verb_t, vmin, vmax) &&
            hk_ctrl_vertical_center_shift((double)vmin[1], (double)vmax[1],
                                          (double)(gb[1] - gb[4]),
                                          (double)(gb[1] + gb[4]), &shift_y)) {
          float vp[3] = {0};
          if (transform_world_position(verb_t, vp)) {
            double target_y = (double)vp[1] + shift_y;
            if (isfinite((float)target_y) && fabs(shift_y) < 1.0e6) {
              float moved = (float)target_y;
              // Upstream reasserts its old cached position every tick; when a
              // frame is already aligned this is a no-op and stays idempotent.
              if (shift_y == 0.0 || transform_set_world_position(verb_t, (float[3]){vp[0], moved, vp[2]})) {
                vmin[1] += (float)shift_y;
                vmax[1] += (float)shift_y;
                verb_aligned = 1;
              }
            }
          }
        }
        float desired_top = glyph_bottom - gap;
        double limit = 0.0;
        int have_limit = 0;
        if (verb_aligned &&
            hk_ctrl_desc_top_limit((double)vmin[1], (double)glyph_bottom,
                                   (double)gap, &limit) &&
            isfinite((float)limit)) {
          desired_top = (float)limit;
          have_limit = 1;
        } else if (glyph_valid) {
          // No usable verb measurement this frame: never pull the description
          // upward past the previously safe glyph-only limit.
          have_limit = 1;
        }
        if (have_limit && dmax[1] > desired_top + 0.002f) {
          float dnew[3] = { dp[0], dp[1] + desired_top - dmax[1], dp[2] };
          transform_set_world_position(tdt, dnew);
        }
        if (g_ctrl_align_logs < 4) {
          g_ctrl_align_logs++;
          rp_log(TAG, "control prompt bounds: glyphValid=%d pair=%d glyphCenter=(%.5f,%.5f) glyphExt=(%.5f,%.5f) verbY=[%.5f,%.5f] glyphY=[%.5f,%.5f] verbX=[%.5f,%.5f] glyphX=[%.5f,%.5f] shiftY=%.5f aligned=%d descTopLimit=%.5f gap=%.5f",
                 glyph_valid, verb_pair, gb[0], gb[1], gb[3], gb[4],
                 verb_aligned ? vmin[1] - (float)shift_y : 0.0f,
                 verb_aligned ? vmax[1] - (float)shift_y : 0.0f,
                 gb[1] - gb[4], gb[1] + gb[4],
                 verb_aligned ? vmin[0] : 0.0f, verb_aligned ? vmax[0] : 0.0f,
                 gb[0] - gb[3], gb[0] + gb[3], shift_y, verb_aligned,
                 desired_top, gap);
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
