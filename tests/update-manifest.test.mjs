import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { execFileSync, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';

test('release manifest uses only the selected repository and hashes its artifacts', () => {
  const dir = mkdtempSync(join(tmpdir(), 'tailremote-manifest-'));
  try {
    const names = ['1807TailRemote-9.8.7-arm64.zip', '1807TailRemote-9.8.7-arm64.dmg',
      '1807TailRemote-9.8.7-windows-x64.zip', '1807TailRemote-9.8.7-windows-x64-setup.exe'];
    for (const name of names) writeFileSync(join(dir, name), name);
    const output = join(dir, 'latest.json');
    for (const repo of ['nbzezo/1807tailremote', 'example/another-fork']) {
      execFileSync(process.execPath, ['scripts/generate-latest-json.mjs', '--version', '9.8.7',
        '--repo', repo, '--artifacts-dir', dir, '--output', output]);
      const manifest = JSON.parse(readFileSync(output, 'utf8'));
      assert.equal(manifest.version, '9.8.7');
      assert.equal(Object.keys(manifest.platforms).length, 3);
      for (const asset of Object.values(manifest.platforms)) {
        assert.equal(asset.urls.length, 1);
        assert.ok(asset.urls[0].startsWith(`https://github.com/${repo}/releases/download/v9.8.7/`));
        const name = asset.urls[0].split('/').at(-1);
        assert.equal(asset.sha256, createHash('sha256').update(name).digest('hex'));
      }
    }
    rmSync(join(dir, names[0]));
    const failed = spawnSync(process.execPath, ['scripts/generate-latest-json.mjs',
      '--version', '9.8.7', '--artifacts-dir', dir, '--output', output], { encoding: 'utf8' });
    assert.notEqual(failed.status, 0);
    assert.match(failed.stderr, /Missing release artifacts/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
