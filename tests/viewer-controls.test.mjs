import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

function setup() {
  class Node {
    children = []; attrs = {}; listeners = {}; style = {}; open = false;
    append(...nodes) { this.children.push(...nodes); }
    replaceChildren(...nodes) { this.children = nodes; }
    setAttribute(key, value) { this.attrs[key] = value; }
    addEventListener(key, fn) { this.listeners[key] = fn; }
    show() { this.open = true; }
    close() { this.open = false; this.listeners.close?.(); }
    focus() {}
    contains() { return false; }
  }
  const nodes = new Map();
  const get = id => { if (!nodes.has(id)) nodes.set(id, new Node()); return nodes.get(id); };
  const stored = new Map();
  let disconnected = 0, releases = 0;
  const context = vm.createContext({
    document: { getElementById: get, createElement: () => new Node(), addEventListener() {} },
    localStorage: { setItem: (k,v) => stored.set(k,v) },
    t: key => key, clearInterval, setInterval,
  });
  const source = readFileSync(new URL('../web/panels.js', import.meta.url), 'utf8')
    .replace(/^import[\s\S]*?;\s*/gm, '').replace(/^export /gm, '');
  vm.runInContext(source + '\nglobalThis.install = installPanels;', context);
  const api = context.install({
    panel: get('panel'), toolbar: get('toolbar'), stage: get('stage'), touchViewer: true,
    input: { releaseAll() { releases++; } }, getPrefs: () => ({}), getDisplay: () => ({}),
    getHost: () => ({ name: '<My remote PC>' }), clearHideTimer() {}, scheduleHide() {},
    disconnect() { disconnected++; },
  });
  return { api, get, stored, disconnected: () => disconnected, releases: () => releases };
}

test('session menu names the host and disconnects only on explicit action', () => {
  const s = setup();
  s.get('sessionButton').onclick();
  assert.equal(s.disconnected(), 0);
  assert.equal(s.get('panelContent').children[0].textContent, '<My remote PC>');
  s.get('panelContent').children.at(-1).onclick();
  assert.equal(s.disconnected(), 1);
  assert.equal(s.releases(), 1);
});

test('gesture help is acknowledged and can be reopened from the session menu', () => {
  const s = setup();
  s.api.showGestureHelp();
  assert.equal(s.get('panel').open, true);
  assert.equal(s.stored.has('tailremote.gesturesSeen'), false);
  s.get('panelContent').children.at(-1).onclick();
  assert.equal(s.stored.get('tailremote.gesturesSeen'), '1');
  assert.equal(s.get('panel').open, false);
  s.get('sessionButton').onclick();
  s.get('panelContent').children[1].onclick();
  assert.equal(s.get('panel').open, true);
  assert.equal(s.get('panelContent').children[0].textContent, 'ux.gestures');
  assert.equal(s.disconnected(), 0);
});
