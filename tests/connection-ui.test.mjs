import test from 'node:test';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { readFileSync } from 'node:fs';

function setup() {
  const nodes = new Map();
  const get = id => {
    if (!nodes.has(id)) {
      const classes = new Set();
      nodes.set(id, { hidden: false, dataset: {}, textContent: '',
        classList: { add: x => classes.add(x), remove: x => classes.delete(x),
          contains: x => classes.has(x), toggle: (x, value) => value ? classes.add(x) : classes.delete(x) },
      });
    }
    return nodes.get(id);
  };
  let nextTimer = 0;
  const timers = new Map();
  const addTimer = (fn, delay) => { timers.set(++nextTimer, { fn, delay }); return nextTimer; };
  const session = { pc: { iceConnectionState: 'new', connectionState: 'new', getStats: () => new Promise(() => {}) } };
  const context = vm.createContext({
    document: { getElementById: get, addEventListener() {} },
    sessionStorage: { getItem: () => null, removeItem() {} },
    t: (key, vars) => key + (vars ? JSON.stringify(vars) : ''), onLanguageChange() {},
    setTimeout: addTimer, clearTimeout: id => timers.delete(id),
    setInterval: addTimer, clearInterval: id => timers.delete(id), Date,
  });
  const source = readFileSync(new URL('../web/overlay.js', import.meta.url), 'utf8')
    .replace(/^import .*;\s*$/gm, '').replace(/^export /gm, '');
  vm.runInContext(source + '\nglobalThis.ui = { initOverlay, show: (...args) => showConnection(...args), start: s => startSlowConnectDiag(s), clear: () => clearSlowConnect() };', context);
  context.ui.initOverlay({
    getHost: () => ({ name: 'My PC', codecs: ['H264'] }),
    getDisplay: () => ({ id: 'win-1', name: '<Editor>' }),
    getPrefs: () => ({ codec: 'auto' }), getCurrent: () => session,
    clearConnectOverlay() {}, reveal() {},
  });
  return { get, timers, session, ui: context.ui };
}

test('startup recovery appears even when getStats never resolves', () => {
  const s = setup();
  s.ui.show('Connecting');
  s.ui.start(s.session);
  assert.equal(s.get('connectionTarget').textContent, 'My PC · <Editor>');
  assert.match(s.get('connectionSub').textContent, /conn.progressOffer/);
  const deadline = [...s.timers.values()].find(t => t.delay === 20000);
  const poll = [...s.timers.values()].find(t => t.delay === 4000);
  poll.fn();
  deadline.fn();
  assert.equal(s.get('connectionTitle').textContent, 'conn.timeout');
  assert.equal(s.get('reconnect').hidden, false);
  assert.equal(s.get('chooseDisplay').hidden, false);
  assert.equal(s.get('fallbackH264Button').hidden, false);
  assert.equal(s.get('connectionDetails').open, false);
  assert.match(s.get('connectionDiagnostic').textContent, /ICE: new/);
});

test('clearing startup timers cancels the recovery deadline', () => {
  const s = setup();
  s.ui.show('Connecting');
  s.ui.start(s.session);
  s.ui.clear();
  assert.equal(s.timers.size, 0);
});

test('a successful connection is never overwritten by a late startup deadline', () => {
  const s = setup();
  s.ui.show('Connecting');
  s.ui.start(s.session);
  s.get('connection').hidden = true;
  [...s.timers.values()].find(t => t.delay === 20000).fn();
  assert.equal(s.get('connection').hidden, true);
  assert.equal(s.get('reconnect').hidden, true);
});
