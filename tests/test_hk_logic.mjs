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

console.log(`RESULT: ${passed} passed, ${failed} failed`);
process.exitCode = failed === 0 ? 0 : 1;
