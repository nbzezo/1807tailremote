import test from 'node:test';
import assert from 'node:assert/strict';
import { fillRatio, pickFitMode } from '../web/auto-fit.js';

const MONITOR_MODES = [
  { width: 2560, height: 1440 },
  { width: 2560, height: 1080 },
  { width: 1920, height: 1200 },
  { width: 1920, height: 1080 },
  { width: 1680, height: 1050 },
  { width: 1600, height: 1200 },
  { width: 1280, height: 1024 },
  { width: 1280, height: 720 },
];

test('fillRatio is 1 for a matching shape and below 1 when letterboxed', () => {
  assert.equal(fillRatio(1920, 1080, 960, 540), 1);
  assert.ok(Math.abs(fillRatio(1920, 1080, 1440, 900) - 0.9) < 1e-9); // 16:9 in 16:10
  assert.equal(fillRatio(0, 1080, 100, 100), 0);
});

test('a 16:10 window switches a 16:9 monitor to the closest-size 16:10 mode', () => {
  const next = pickFitMode(MONITOR_MODES, 1440, 900, { width: 2560, height: 1440 });
  assert.deepEqual(next, { width: 1920, height: 1200 });
});

test('keeps the current mode when it already fills the window', () => {
  assert.equal(pickFitMode(MONITOR_MODES, 1600, 900, { width: 2560, height: 1440 }), null);
});

test('does not switch for a gain below 3%', () => {
  // A 1920x1050 browser window: 16:9 already covers ~98%.
  assert.equal(pickFitMode(MONITOR_MODES, 1920, 1050, { width: 1920, height: 1080 }), null);
});

test('ignores modes far smaller than the current resolution', () => {
  // 1600x1200 and 1280x1024 fit a 4:3 window better, but both are under 55% of 2560x1440's
  // pixels, so the best remaining shape (16:10) is used.
  const next = pickFitMode(MONITOR_MODES, 1200, 900, { width: 2560, height: 1440 });
  assert.deepEqual(next, { width: 1920, height: 1200 });
  // From 1920x1080 the 4:3 mode is within budget and wins.
  assert.deepEqual(pickFitMode(MONITOR_MODES, 1200, 900, { width: 1920, height: 1080 }), { width: 1600, height: 1200 });
});

test('a portrait phone gains nothing from landscape-only monitor modes', () => {
  assert.equal(pickFitMode(MONITOR_MODES, 390, 844, { width: 1920, height: 1080 }), null);
});

test('ultra-wide windows pick the ultra-wide mode', () => {
  const next = pickFitMode(MONITOR_MODES, 2560, 1080, { width: 2560, height: 1440 });
  assert.deepEqual(next, { width: 2560, height: 1080 });
});

test('a portrait virtual-size mode is used for a portrait viewer', () => {
  const modes = [...MONITOR_MODES, { width: 1080, height: 1920 }];
  assert.deepEqual(pickFitMode(modes, 390, 844, { width: 1920, height: 1080 }), { width: 1080, height: 1920 });
});

test('bad input returns null', () => {
  assert.equal(pickFitMode(null, 100, 100, { width: 1, height: 1 }), null);
  assert.equal(pickFitMode(MONITOR_MODES, 0, 100, { width: 1920, height: 1080 }), null);
  assert.equal(pickFitMode(MONITOR_MODES, 100, 100, null), null);
  assert.equal(pickFitMode([{ width: 'x' }], 100, 100, { width: 1920, height: 1080 }), null);
});
