import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';

function setup(decodingInfo) {
  const cached = new Map();
  const context = vm.createContext({
    navigator: { userAgent: 'mobile-test', mediaCapabilities: { decodingInfo } },
    localStorage: { getItem: k => cached.get(k), setItem: (k, v) => cached.set(k, v) },
    setTimeout, clearTimeout,
  });
  const source = readFileSync(new URL('../web/codec.js', import.meta.url), 'utf8').replace(/^export /gm, '');
  vm.runInContext(source + '\nglobalThis.offer = setViewerOffer;', context);
  return { offer: context.offer, cached };
}

const sdp = 'v=0\r\na=fmtp:96 packetization-mode=1;profile-level-id=42e01f\r\n';

test('a pending mobile decoder probe still produces an offer without caching a negative result', async () => {
  const s = setup(() => new Promise(() => {}));
  let local;
  await s.offer({
    createOffer: async () => ({ type: 'offer', sdp }),
    setLocalDescription: async value => { local = value; },
  }, { pixelWidth: 1280, pixelHeight: 720 }, 60, 'H264');
  assert.equal(local.sdp, sdp);
  assert.equal(s.cached.size, 0);
});

test('a synchronous decoder API failure keeps the original offer usable', async () => {
  const s = setup(() => { throw new TypeError('unsupported configuration'); });
  let local;
  await s.offer({
    createOffer: async () => ({ type: 'offer', sdp }),
    setLocalDescription: async value => { local = value; },
  }, { pixelWidth: 1280, pixelHeight: 720 }, 60, 'H264');
  assert.equal(local.sdp, sdp);
});
