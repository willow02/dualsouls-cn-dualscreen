// Host unit tests for the C logic shared verbatim with the Android library.
// run_logic_tests.ps1 compiles native/portable/hk_logic.c to freestanding
// WebAssembly with NDK clang, then this Node script exercises its exports.
// No Android, JNI, IL2CPP, UI or emulator is involved.
import fs from 'node:fs';
import process from 'node:process';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const here = path.dirname(fileURLToPath(import.meta.url));
const bytes = fs.readFileSync(path.join(here, 'hk_logic.wasm'));
const { instance } = await WebAssembly.instantiate(bytes, {});
const w = instance.exports;
const mem = new DataView(w.memory.buffer);
let passed = 0, failed = 0;
const check = (cond, label) => {
  if (cond) passed += 1;
  else { failed += 1; console.log(`FAIL ${label}`); }
};
const near = (a, b, eps) => Math.abs(a - b) <= eps;
const nearZero = (v) => near(v, 0, 1e-12);
const ints = (values, at = 1024) => {
  values.forEach((v, i) => mem.setInt32(at + i * 4, v, true));
  return at;
};
const readInt = (at, i) => mem.getInt32(at + i * 4, true);
const bounds = (values, at = 32768) => {
  values.forEach((v, i) => mem.setFloat64(at + i * 8, v, true));
  return at;
};
const cam = (values, at = 32864) => {
  values.forEach((v, i) => mem.setFloat64(at + i * 8, v, true));
  return at;
};
const outX = 33008, outY = 33016;
const norm = (x, y, cx, cy, halfW, halfH) =>
  w.hk_world_to_norm(x, y, cx, cy, halfW, halfH, outX, outY) ?
    [mem.getFloat64(outX, true), mem.getFloat64(outY, true)] : null;
const menu = (b, c, halfW, halfH, lo, hi) =>
  w.hk_menu_target_from_bounds(b, c, halfW, halfH, lo, hi, outX, outY) ?
    [mem.getFloat64(outX, true), mem.getFloat64(outY, true)] : null;

// Charm row -> id: sorted equippedCharms list, arbitrary length, no 40 cap.
{
  const ids = ints([5, 19, 20, 23, 100]);
  let got = 0;
  for (const [row, expected] of [[0, 5], [1, 19], [2, 20], [4, 100]]) {
    const ok = w.hk_charm_for_sorted_row(ids, 5, row, outX);
    got = mem.getInt32(outX, true);
    check(ok === 1 && got === expected, `charm row ${row} maps to ${expected} (got ${got})`);
  }
  check(w.hk_charm_for_sorted_row(ids, 5, 5, outX) === 0, 'charm row at count is rejected');
  check(w.hk_charm_for_sorted_row(ids, 5, 99, outX) === 0, 'charm row 99 is not in a 5-element list');
  check(w.hk_charm_for_sorted_row(ids, 5, 0xffffffff, outX) === 0, 'charm negative/huge row is rejected');
  check(w.hk_charm_for_sorted_row(ids, 5, 0, 0) === 0, 'charm null output is rejected');
  check(w.hk_charm_for_sorted_row(0, 5, 0, outX) === 0, 'charm null input is rejected');
  check(w.hk_charm_for_sorted_row(ids, 0, 0, outX) === 0, 'charm empty list is rejected');
  const unsorted = ints([20, 7]);
  check(w.hk_charm_for_sorted_row(unsorted, 2, 0, outX) === 0, 'unsorted list is rejected by lookup');
  check(w.hk_charm_sort_ascending(unsorted, 2) === 1 && readInt(unsorted, 0) === 7 && readInt(unsorted, 1) === 20, 'ascending sort');
  check(w.hk_charm_for_sorted_row(unsorted, 2, 1, outX) === 1 && mem.getInt32(outX, true) === 20, 'sorted list row lookup');
  const big = 4096;
  const many = new Int32Array(big);
  for (let i = 0; i < big; i++) many[i] = i * 3 + 1;
  ints(many);
  check(w.hk_charm_for_sorted_row(1024, big, big - 1, outX) === 1 && mem.getInt32(outX, true) === many[big - 1], '4096-charm synthetic list uses its real length');
  check(w.hk_charm_for_sorted_row(1024, big, big, outX) === 0, '4096-charm list rejects row==count');
  check(w.hk_charm_for_sorted_row(1024, big, 40, outX) === 1 && mem.getInt32(outX, true) === many[40], 'row 40 is resolved from data, not rejected by old cap');
}

// World/renderer -> normalised screen coordinates under every live aspect.
{
  const H = 7.665;
  const aspects = [1240 / 1080, 4 / 3, 3 / 2, 16 / 10, 16 / 9];
  for (const aspect of aspects) {
    const W = H * aspect;
    let p = norm(123 - W, 456 + H, 123, 456, W, H);
    check(p && near(p[0], 0, 1e-12) && near(p[1], 0, 1e-12), `top-left with aspect ${aspect}`);
    p = norm(123 + W, 456 - H, 123, 456, W, H);
    check(p && near(p[0], 1, 1e-12) && near(p[1], 1, 1e-12), `bottom-right with aspect ${aspect}`);
    p = norm(123, 456, 123, 456, W, H);
    check(p && near(p[0], 0.5, 1e-12) && near(p[1], 0.5, 1e-12), `centre with aspect ${aspect}`);
  }
  check(norm(0, 0, 0, 0, 0, H) === null, 'zero half-width rejected');
  check(norm(0, 0, 0, 0, H, -1) === null, 'negative half-height rejected');
  check(norm(NaN, 0, 0, 0, H, H) === null, 'NaN world x rejected');
  check(norm(0, Infinity, 0, 0, H, H) === null, 'infinite world y rejected');
  check(w.hk_world_to_norm(0, 0, 0, 0, H, H, 0, outY) === 0, 'null output rejected');
}

// Bright live Renderer bounds -> menu tap targets; no magic selection IDs.
{
  const c = cam([100, 200]);
  const H = 5, W = H * 16 / 9;
  let b = bounds([100, 200, 0, 0.4, 0.2, 0.1]);
  let p = menu(b, c, W, H, 0.18, 0.84);
  check(p && near(p[0], 0.5, 1e-12) && near(p[1], 0.5, 1e-12), 'visible bounds centre becomes tap target');
  b = bounds([100, 200 + H * 0.80, 0, 0.4, 0.2, 0.1]); // ny=.10
  check(menu(b, c, W, H, 0.18, 0.84) === null, 'above-band bounds clipped');
  b = bounds([100, 200 - H * 0.80, 0, 0.4, 0.2, 0.1]); // ny=.90
  check(menu(b, c, W, H, 0.18, 0.84) === null, 'below-band bounds clipped');
  b = bounds([100 + W * 0.65, 200, 0, 0.4, 0.2, 0.1]);
  p = menu(b, c, W, H, 0.18, 0.84);
  check(p && near(p[0], 0.825, 1e-12), 'right-column target uses live camera aspect');
  const widerW = H * 16 / 8;
  p = menu(b, c, widerW, H, 0.18, 0.84);
  check(p && p[0] < 0.825, 'same renderer at wider live aspect moves toward centre');
  b = bounds([100, 200, 0, 0, 0.2, 0.1]);
  check(menu(b, c, W, H, 0.18, 0.84) === null, 'zero width renderer skipped');
  b = bounds([100, 200, 0, -1, 0.2, 0.1]);
  check(menu(b, c, W, H, 0.18, 0.84) === null, 'negative width renderer skipped');
  b = bounds([100, NaN, 0, 0.4, 0.2, 0.1]);
  check(menu(b, c, W, H, 0.18, 0.84) === null, 'non-finite bounds skipped');
  b = bounds([100, 200, 0, 0.4, 0.2, 0.1]);
  check(menu(b, c, W, 0, 0.18, 0.84) === null, 'zero camera extent skipped');
  check(menu(0, c, W, H, 0.18, 0.84) === null, 'null bounds skipped');
}

// Temporary TMP textBounds / tight bounds alignment, including wrapped and
// one-line trailing-advance cases.  These are the exact arithmetic branches
// called by dialogue_fix.c (compile-time shared pure C function).
{
  const width = 11.1875, rect = -10.7315, measuredCx = -3.3747, frameX = 0.006;
  const bias = width * 0.1244;
  const shift = w.hk_dialogue_shift_x(rect, measuredCx, frameX, bias, 0, 30);
  const expected = frameX + bias - (rect + measuredCx);
  check(near(shift, expected, 1e-6) && Math.abs(shift) < 30, 'single-line trailing-advance alignment');
  check(near(rect + measuredCx + shift, frameX + bias, 1e-6), 'one-line layout centre lands on ornament axis + bias');
  check(near(w.hk_dialogue_shift_x(rect, measuredCx, frameX, bias, 0, 2), 0, 1e-12), 'implausible measured jump rejected');
  check(near(w.hk_dialogue_shift_x(-1.5, -3.25, 0.25, 0, 0, 30), 5, 1e-12), 'wrapped multi-line uses tight centre without bias');
  check(near(w.hk_dialogue_shift_x(0, 0, 0.001, 0, 0, 30), 0.001, 1e-12), 'tiny residual applied');
  check(near(w.hk_dialogue_shift_x(0, 0, 0.0, 0, 0, 30), 0.0, 1e-12), 'exact alignment yields zero');
  check(near(w.hk_dialogue_shift_x(0, 0, 35, 0, 0, 30), 0, 1e-12), 'over-limit shift rejected');
  check(near(w.hk_dialogue_shift_x(NaN, 0, 0, 0, 0, 30), 0, 1e-12), 'NaN measurement rejected');
  check(near(w.hk_dialogue_shift_x(0, 0, 1, 0, 0, -1), 0, 1e-12), 'invalid shift limit rejected');
}

// Inventory control prompt: align PRESS with the button icon using measured
// world bounds, independent of item name, verb text or font metrics.
{
  const shift = (vlo, vhi, glo, ghi) => w.hk_ctrl_vertical_center_shift(vlo, vhi, glo, ghi, outX) ?
    mem.getFloat64(outX, true) : null;
  check(near(shift(0.70, 1.20, 0.60, 1.40), 0.05, 1e-12), 'verb moves down to the glyph vertical centre');
  check(near(shift(1.00, 1.40, 0.50, 1.10), -0.40, 1e-12), 'tall icon below verb moves verb upward');
  check(near(shift(-4.9, -4.1, -5.7, -3.3), 0, 1e-12), 'already aligned prompt needs no shift');
  check(near(shift(100.2, 100.8, 100.9, 101.1), 0.5, 1e-12), 'tiny narrow verb aligns by its own centre, not a fixed value');
  check(near(shift(0.70, 1.20, 0.60, 1.40), shift(30.70, 31.20, 30.60, 31.40), 1e-12), 'alignment is translation invariant');
  check(shift(1, 1, 0, 1) === null, 'zero-height verb bounds are rejected');
  check(shift(1, 0, 0, 1) === null, 'inverted verb bounds are rejected');
  check(shift(0, 1, 1, 1) === null, 'zero-height glyph bounds are rejected');
  check(shift(NaN, 1, 0, 1) === null, 'NaN verb bound is rejected');
  check(shift(0, 1, 0, Infinity) === null, 'infinite glyph bound is rejected');
  check(w.hk_ctrl_vertical_center_shift(0, 1, 0, 1, 0) === 0, 'null alignment output is rejected');
}

// Description avoidance uses the lower real rendered bottom, not a guessed
// fixed offset or item-specific baseline.
{
  const limit = (vb, gb, gap) => w.hk_ctrl_desc_top_limit(vb, gb, gap, outX) ?
    mem.getFloat64(outX, true) : null;
  check(near(limit(0.78, 0.75, 0.08), 0.67, 1e-12), 'glyph bottom limits description when lower');
  check(near(limit(0.72, 0.75, 0.08), 0.64, 1e-12), 'verb bottom limits description when lower');
  check(near(limit(0.74, 0.74, 0.08), 0.66, 1e-12), 'equal bottoms use that shared bottom');
  check(near(limit(-2.4, -1.2, 0), -2.4, 1e-12), 'zero gap and negative coordinates supported');
  check(near(limit(123.25, 123.25, 0.5), 122.75, 1e-12), 'arbitrary world coordinate and gap');
  check(limit(1, 1, -0.01) === null, 'negative gap is rejected');
  check(limit(NaN, 1, 0.1) === null, 'NaN verb bottom is rejected');
  check(limit(1, Infinity, 0.1) === null, 'infinite glyph bottom is rejected');
  check(limit(1, 1, NaN) === null, 'NaN gap is rejected');
  check(w.hk_ctrl_desc_top_limit(1, 1, 0.1, 0) === 0, 'null description limit output is rejected');
}

// Inventory entries without a control prompt still have to put Text Desc below
// the actual title glyph box.  These values are a real live measurement from
// the cloned city-crest inventory entry (v1.0.8 bug); all numbers are world
// coordinates, with +Y up.  Nothing here uses an item id, item name or text.
{
  const shift = (...args) => w.hk_detail_desc_shift_y(...args, outX) ?
    mem.getFloat64(outX, true) : null;
  const titleLo = 19996.94727, titleHi = 19998.06641;
  const descLo = 19998.32617, descHi = 20000.96289;
  const measured = shift(titleLo, titleHi, descLo, descHi, 0, 16);
  const expected = titleLo - 0.2 - descHi;
  check(near(measured, expected, 1e-9) && measured < 0, 'unhinted description moves down to the measured title bottom');
  check(near(descHi + measured, titleLo - 0.2, 1e-9), 'moved description top starts at live gap below title');
  check(near(shift(titleLo, titleHi, descLo + measured, descHi + measured, 0, 16), 0, 1e-9),
    're-measuring the corrected description produces zero shift (idempotent)');
  check(near(shift(titleLo, titleHi, descLo, descHi, 0.8, 16), titleLo - 0.4 - descHi, 1e-9),
    'positive live control band increases the title-to-description gap');
  check(near(shift(titleLo, titleHi, descLo, descHi, -2, 16), expected, 1e-9),
    'negative band falls back to the same minimum gap as upstream Mathf.Max');
  check(near(shift(100, 101, 99, 99.8, 0, 16), 0, 1e-12), 'already separated description is not pulled upward');
  check(near(shift(0, 1, -1.8, -1.0, 0, 16), 0.8, 1e-12), 'arbitrary/negative world coordinates supported');
  check(near(shift(titleLo - 40000, titleHi - 40000, descLo - 40000, descHi - 40000, 0, 16), measured, 1e-9),
    'translation of the whole frame is invariant');
  check(shift(0, 1, -0.2, 0.8, 0, 0.1) === null, 'implausible large jump rejected by shift guard');
  check(shift(1, 1, 0, 1, 0, 16) === null, 'zero-height title bounds rejected');
  check(shift(1, 0, 0, 1, 0, 16) === null, 'inverted title bounds rejected');
  check(shift(0, 1, 1, 1, 0, 16) === null, 'zero-height description bounds rejected');
  check(shift(0, 1, 1, NaN, 0, 16) === null, 'NaN description bound rejected');
  check(shift(NaN, 1, 0, 1, 0, 16) === null, 'NaN title bound rejected');
  check(shift(0, 1, 0, 1, Infinity, 16) === null, 'non-finite live band rejected');
  check(shift(0, 1, 0, 1, 0, -1) === null, 'invalid shift limit rejected');
  check(w.hk_detail_desc_shift_y(0, 1, 0, 1, 0, 16, 0) === 0, 'null shift output rejected');
}

// Bottom charm detail repair: anchor the title's measured box, then derive the
// description top from that same measured title height.  Use the real tight
// controls plus a synthetic box whose expected shifts are computed by hand; no
// charm id, text, or screen pixel participates.
{
  // Four doubles in: title [minx,miny,maxx,maxy], desc [minx,miny,maxx,maxy].
  const boxes = (t, d) => {
    const at = 34768;
    [...t, ...d].forEach((v, i) => mem.setFloat64(at + i * 8, v, true));
    return at;
  };
  const outs = [35200, 35208, 35216, 35224];
  const shifts = (t, d, ax, ay, ratio = 1.15625, limit = 16) => {
    const at = boxes(t, d);
    return w.hk_charm_detail_shifts(at, at + 32, ax, ay, ratio, limit,
                                    ...outs) ?
      outs.map((p) => mem.getFloat64(p, true)) : null;
  };
  const title = [1, 10, 6, 12];
  const desc = [2, 0, 20, 8];
  const titleAnchor = [1, 10];
  let s = shifts(title, desc, ...titleAnchor);
  check(s !== null && near(s[0], 0, 1e-12) && near(s[1], -2, 1e-12),
    'title tight box lands at its stable shared anchor');
  check(s !== null && near(s[2], -1, 1e-12), 'description left uses measured title anchor, not its stale raw pivot');
  check(s !== null && near(s[3], -0.3125, 1e-12), 'description top derived from measured title height');
  check(s !== null && near(title[3] + s[1] - (desc[3] + s[3]), 1.15625 * (title[3] - title[1]), 1e-4),
    'final description-to-title top distance equals ratio times measured title height');
  check(s !== null && near(desc[0] + s[2], title[0] + s[0], 1e-9), 'title and description share final left edge');
  const fixedTitle = title.map((v, i) => v + s[i % 2 === 0 ? 0 : 1]);
  const fixedDesc = desc.map((v, i) => v + s[i % 2 === 0 ? 2 : 3]);
  let again = shifts(fixedTitle, fixedDesc, ...titleAnchor);
  check(again !== null && again.every((v) => near(v, 0, 1e-5)), 're-measurement is idempotent after applying shifts');
  // Same layout frame translated into negative coordinates must yield the same
  // relative shifts for any glyph widths/height.
  const variedTitle = [123.4, 55.3, 180.2, 58.1];
  const variedDesc = [111.1, 39.4, 501.3, 50.6];
  const baseline = shifts(variedTitle, variedDesc, 124.8, 56.9);
  // Shift both boxes by the same -50000 on both axes.
  const shiftedTitle = variedTitle.map((v) => v - 50000);
  const shiftedDesc = variedDesc.map((v) => v - 50000);
  const translated = shifts(shiftedTitle, shiftedDesc, 124.8 - 50000, 56.9 - 50000);
  check(baseline !== null && translated !== null && baseline.every((v, i) => near(v, translated[i], 1e-7)),
    'title/description shifts are translation invariant at arbitrary world coordinates');
  const wideTitle = [0, 10, 400, 12.8];
  const normalWidth = shifts([0, 10, 80, 12.8], [1.5, -1.2, 52, 7.5], 0.5, 12.0);
  const wideWidth = shifts(wideTitle, [1.5, -1.2, 52, 7.5], 0.5, 12.0);
  check(normalWidth && wideWidth && near(normalWidth[3], wideWidth[3], 1e-12) && near(normalWidth[2], wideWidth[2], 1e-12),
    'description shifts depend on measured height, not title width or text length');
  check(shifts(title, desc, ...titleAnchor, 0, 16) === null, 'zero layout ratio rejected');
  check(shifts(title, desc, ...titleAnchor, -1, 16) === null, 'negative layout ratio rejected');
  check(shifts(title, desc, ...titleAnchor, NaN, 16) === null, 'NaN layout ratio rejected');
  check(shifts(title, desc, ...titleAnchor, 1.15625, 0.01) === null, 'implausibly large correction rejected');
  check(shifts([1, 1, 2, 1], desc, 1, 2) === null, 'zero-height title box rejected');
  check(shifts(title, [0, 1, 1, NaN], ...titleAnchor) === null, 'non-finite description box rejected');
  check(w.hk_charm_detail_shifts(boxes(title, desc), boxes(title, desc) + 32, 0, 0, 1.15625, 16, 0, 0, 0, 0) === 0,
    'null output pointers rejected');
}

// Map pan limits: actual world-space extents and live orthographic extents.
// The formula guarantees the selected fraction of the limiting box overlaps
// the viewport; it is translation/area/room independent.
{
  const lim = (...args) => {
    const a = 36000, b = 36008;
    return w.hk_map_pan_limits(...args, a, b) ?
      [mem.getFloat64(a, true), mem.getFloat64(b, true)] : null;
  };
  const H = 7.2929, aspect = 4 / 3;
  const contentW = H * aspect / 1.05, contentH = H / 1.05;
  let l = lim(contentW, contentH, H * aspect, H, 0.5);
  check(l !== null && near(l[0], H * aspect, 1e-9) && near(l[1], H, 1e-9),
    '1x fit with padding allows half-viewport overscroll instead of zero');
  check(l !== null && l[0] > 0 && l[1] > 0, '1x supports both axes');
  for (const zoom of [1.05, 1.25, 2, 3.7, 6]) {
    const vw = H * aspect / zoom, vh = H / zoom;
    const z = lim(contentW, contentH, vw, vh, 0.5);
    check(z !== null && near(z[0], contentW, 1e-9) && near(z[1], contentH, 1e-9),
      `zoom ${zoom}: at least half the map can stay on screen on each axis`);
      check(z !== null && z[0] > H * aspect * (1 - 1 / zoom) && z[1] >= vh - 1e-9,
      `zoom ${zoom}: bound does not reduce the useful pan range`);
  }
  for (const f of [0.35, 0.5, 1]) {
    const V = 3.2, C = 5.5, a = lim(C, C, V, V, f);
    // overlap at the positive boundary is view+content-maxPan = 2*f*min.
    check(a !== null && near(V + C - a[0], 2 * f * V, 1e-9), `wider map zoom bound matches fraction ${f}`);
    const b = lim(C, C, V + 4, V + 4, f);
    check(b !== null && near((V + 4) + C - b[0], 2 * f * C, 1e-9), `smaller map fraction ${f} bound is exact`);
  }
  check(lim(NaN, 1, 1, 1, 0.5) === null, 'non-finite content rejected');
  check(lim(1, 1, 0, 1, 0.5) === null, 'zero view half extent rejected');
  check(lim(1, 1, -1, 1, 0.5) === null, 'negative extent rejected');
  check(lim(1, 1, 1, Infinity, 0.5) === null, 'infinite extent rejected');
  check(lim(1, 1, 1, 1, -0.01) === null, 'negative visible fraction rejected');
  check(lim(1, 1, 1, 1, 1.01) === null, 'visible fraction above one rejected');
  check(lim(1, 1, 1, 1, NaN) === null, 'NaN visible fraction rejected');
  check(w.hk_map_pan_limits(1, 1, 1, 1, 0.5, 0, outY) === 0, 'null pan limit output rejected');

  const clamp = (x, y, lx, ly) =>
    w.hk_map_clamp_pan(x, y, lx, ly, outX, outY) ?
      [mem.getFloat64(outX, true), mem.getFloat64(outY, true)] : null;
  let c = clamp(0.2, -0.3, 1, 1);
  check(c !== null && near(c[0], 0.2, 1e-12) && near(c[1], -0.3, 1e-12), 'in-bound pan is unchanged');
  c = clamp(2.5, -9, 1, 0.75);
  check(c !== null && near(c[0], 1, 0) && near(c[1], -0.75, 0), 'overshoot clamps to each independent boundary');
  c = clamp(-2.5, 9, 1, 0.75);
  check(c !== null && near(c[0], -1, 0) && near(c[1], 0.75, 0), 'opposite directions clamp symmetrically');
  c = clamp(0.2, -0.3, 0, 0);
  check(c !== null && near(c[0], 0, 0) && near(c[1], 0, 0), 'zero limits hold at origin');
  c = clamp(-0, 4, 0, 0.75);
  check(c !== null && near(c[0], 0, 0) && near(c[1], 0.75, 0), 'one axis may be pinned while the other pans');
  c = clamp(0.2, -0.3, 1000, 1000);
  check(c && clamp(c[0], c[1], 1000, 1000).every((v, i) => near(v, c[i], 0)), 'clamp is idempotent');
  check(clamp(NaN, 0, 1, 1) === null && clamp(0, Infinity, 1, 1) === null, 'non-finite pan rejected');
  check(clamp(0, 0, -1, 1) === null && clamp(0, 0, 1, NaN) === null, 'invalid limits rejected');
  check(w.hk_map_clamp_pan(0, 0, 1, 1, 0, outY) === 0, 'null clamp output rejected');
}

// GameMap mirror policy: copy only usable, settled live room geometry; the
// destructive original LevelReady fallback is allowed only without live data.
{
  const roomAt = (offset, values) => {
    for (let i = 0; i < 11; i++) mem.setFloat64(offset + i * 8, values[i], true);
    return offset;
  };
  const usable = (offset) => w.hk_map_room_values_usable(offset);
  const action = (clone, live, refs, scene, door, badScene, settled, liveOk, cloneOk) =>
    w.hk_map_room_sync_action(clone, live, refs, scene, door, badScene,
      settled, liveOk, cloneOk);
  const normal = [0, 0, 240, 85, 0, 0, 0, 0, 0, 0, 0];
  const cliffs = [0, 82, 240, 160, 0, 0, 0, 0, 0, 0, 0];
  const c = roomAt(40000, normal), l = roomAt(40200, cliffs);
  check(usable(c) === 1 && usable(l) === 1, 'normal and manual-offset rooms are usable');
  check(action(c, l, 0, 0, 0, 0, 1, 1, 1) === 1, 'non-trivial origin/size change requests live mirror');
  check(action(l, l, 0, 0, 0, 0, 1, 1, 1) === 0, 'identical settled mirror is left alone');
  check(action(l, l, 1, 0, 0, 0, 1, 1, 1) === 1, 'changed live managed refs request one live mirror');
  check(action(l, l, 0, 1, 0, 0, 1, 1, 1) === 1, 'changed current scene requests one live mirror');
  check(action(l, l, 0, 0, 1, 0, 1, 1, 1) === 1, 'changed door state requests live mirror');
  check(action(l, l, 0, 0, 0, 1, 1, 1, 1) === 1, 'clone scene outside its subtree requests live mirror');
  check(action(l, l, 0, 0, 0, 0, 0, 1, 1) === 0, 'unsettled frame never touches mirror');
  check(action(l, l, 1, 1, 1, 1, 0, 1, 1) === 0, 'transition flags cannot bypass the settled guard');
  check(action(l, l, 0, 0, 0, 0, 1, 1, 1) === 0, 'steady-state sync stays silent (zero per-frame work)');
  check(action(c, c, 0, 0, 0, 0, 1, 1, 1) === 0, 'stable normal room is not rebuilt every frame');

  const room = [12, 7, 100, 80, 0, 41, 23, 3, -4, 90, 70];
  const roomClone = room.slice();
  const base = roomAt(40000, roomClone), live = roomAt(40200, room);
  for (const [index, value, label] of [
    [0, 12.5, 'origin X'], [1, 7.5, 'origin Y'], [2, 101, 'scene width'],
    [3, 81, 'scene height'], [4, 1, 'inRoom'], [5, 42, 'door X'], [6, 24, 'door Y'],
    [7, 4, 'door origin X'], [8, -3, 'door origin Y'], [9, 91, 'door width'],
    [10, 71, 'door height']]) {
    roomClone[index] = value;
    roomAt(base, roomClone);
    check(action(base, live, 0, 0, 0, 0, 1, 1, 1) === 1, `${label} change is detected`);
    roomClone[index] = room[index];
  }
  roomAt(base, roomClone);
  // A cloned position is a PositionCompass output. Different stale values
  // immediately beyond the 11 inputs must neither be read nor trigger a sync.
  mem.setFloat64(base + 11 * 8, 999, true);
  mem.setFloat64(live + 11 * 8, -999, true);
  check(action(base, live, 0, 0, 0, 0, 1, 1, 1) === 0,
    'computed scene position is not an input to sync');
  check(action(base, live, 0, 1, 0, 0, 1, 1, 1) === 1,
    'scene change still positions once even when computed positions differ');
  const next = action(base, live, 0, 0, 0, 0, 1, 1, 1);
  check(next === 0, 'no repeated sync/flags after a scene-change request');
  check(usable(roomAt(40400, [0, 0, 0, 85, 0, 0, 0, 0, 0, 0, 0])) === 0,
    'zero width is unusable');
  check(usable(roomAt(40400, [0, 0, 240, -85, 0, 0, 0, 0, 0, 0, 0])) === 0,
    'negative height is unusable');
  check(usable(roomAt(40400, [0, 0, NaN, 85, 0, 0, 0, 0, 0, 0, 0])) === 0,
    'non-finite dimensions are unusable');
  check(usable(roomAt(40400, [0, 0, 240, 85, 2, 0, 0, 0, 0, 0, 0])) === 0,
    'invalid in-room flag is unusable');
  check(usable(roomAt(40400, [0, 0, 240, 85, 1, 1, 2, 0, 0, 0, 85])) === 0,
    'incomplete door rectangle is unusable');
  check(action(c, l, 0, 0, 0, 0, 1, 0, 1) === 2, 'no live geometry requests original fallback only');
  check(action(c, l, 0, 0, 0, 0, 0, 0, 0) === 0, 'no fallback while load is unsettled');
  check(action(l, l, 0, 0, 0, 0, 1, 0, 1) === 2, 'invalid live source never requests mirror copy');
  check(action(c, l, 0, 0, 0, 0, 1, 1, 0) === 1, 'invalid clone is rebuilt from a usable live map');
  check(w.hk_map_room_values_usable(0) === 0, 'null room state rejected');
  check(w.hk_map_room_sync_action(0, l, 0, 0, 0, 0, 1, 1, 1) === 0, 'null clone state rejected');
}

console.log(`RESULT: ${passed} passed, ${failed} failed`);
process.exitCode = failed === 0 ? 0 : 1;
