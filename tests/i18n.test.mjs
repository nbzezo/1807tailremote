import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

const WEB_DIR = fileURLToPath(new URL('../web/', import.meta.url));

// Evaluate web/i18n.js in an isolated context (exports stripped) and hand back the merged DICT,
// so the test sees exactly the tables the viewer uses after UPDATE/LANGUAGE/DIAG merges.
function loadDictionaries() {
  const source = readFileSync(WEB_DIR + 'i18n.js', 'utf8').replace(/^export\s+/gm, '');
  const context = vm.createContext({
    navigator: { languages: ['en'], language: 'en' },
    localStorage: { getItem: () => null, setItem: () => {}, removeItem: () => {} },
    document: { documentElement: {}, querySelectorAll: () => [] },
  });
  vm.runInContext(`${source}\n;globalThis.__dict = DICT; globalThis.__names = LANGUAGE_NAMES;`, context);
  return { dict: context.__dict, names: context.__names };
}

const placeholders = (text) => [...String(text).matchAll(/\{(\w+)\}/g)].map((m) => m[1]).sort();

test('every language translates every English key', () => {
  const { dict } = loadDictionaries();
  const enKeys = Object.keys(dict.en);
  for (const [lang, table] of Object.entries(dict)) {
    const missing = enKeys.filter((key) => !(key in table));
    assert.deepEqual(missing, [], `${lang} is missing ${missing.length} key(s)`);
    const extra = Object.keys(table).filter((key) => !(key in dict.en));
    assert.deepEqual(extra, [], `${lang} has keys English does not define`);
  }
});

test('translations keep the same {placeholders} as English', () => {
  const { dict } = loadDictionaries();
  for (const [lang, table] of Object.entries(dict)) {
    for (const [key, text] of Object.entries(table)) {
      assert.deepEqual(placeholders(text), placeholders(dict.en[key]), `${lang} ${key}`);
    }
  }
});

test('every language in the picker has a dictionary and vice versa', () => {
  const { dict, names } = loadDictionaries();
  assert.deepEqual(Object.keys(names).sort(), Object.keys(dict).sort());
});

test('keys referenced from HTML and JS exist in the English table', () => {
  const { dict } = loadDictionaries();
  const html = readFileSync(WEB_DIR + 'index.html', 'utf8');
  const used = new Set();
  for (const m of html.matchAll(/data-i18n(?:-title|-placeholder|-aria)?="([^"]+)"/g)) used.add(m[1]);
  for (const file of readdirSync(WEB_DIR).filter((name) => name.endsWith('.js'))) {
    const js = readFileSync(WEB_DIR + file, 'utf8');
    // Only literal keys shaped like "area.name"; dynamic keys are built at runtime.
    for (const m of js.matchAll(/\bt\('([a-z][\w]*\.[\w.]+)'/g)) used.add(m[1]);
  }
  const unknown = [...used].filter((key) => !(key in dict.en));
  assert.deepEqual(unknown, []);
});
