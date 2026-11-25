import assert from 'node:assert/strict';
import test from 'node:test';
import fs from 'node:fs';
import path from 'node:path';
import { Expand, LoadManifest, kDefaultManifest } from '../../Tools/TestPlatform/platform.mjs';
const worktree = path.resolve(import.meta.dirname, '../..');
const temp = process.env.TEMP;
assert.ok(temp && path.resolve(temp).toLowerCase().startsWith('f:\\ailuengine\\testartifacts\\'));

test('inventory includes at least twelve actual oracle sources and five categories', () => {
    const manifest = LoadManifest(kDefaultManifest, worktree);
    assert.ok(manifest.cases.length >= 12);
    assert.deepEqual([...new Set(manifest.cases.map(entry => entry.category))].sort(), ['Benchmark', 'CPU', 'Editor', 'GPU', 'Player']);
    for (const entry of manifest.cases) {
        const variables = Object.fromEntries(['worktree', 'binaries', 'build', 'project', 'output', 'fixture', 'editor', 'mcp', 'python'].map(key => [key, temp]));
        for (const value of [...entry.command, entry.cwd, ...entry.required_paths]) assert.doesNotThrow(() => Expand(value, variables));
    }
});

test('unknown schema, duplicate ids and unknown placeholders are rejected', () => {
    const directory = fs.mkdtempSync(path.join(temp, 'manifest-'));
    const file = path.join(directory, 'bad.json');
    const manifest = LoadManifest(kDefaultManifest, worktree);
    for (const bad of [{ ...manifest, schema_version: 2 }, { ...manifest, cases: [manifest.cases[0], manifest.cases[0]] },
        { ...manifest, cases: [{ ...manifest.cases[0], command: ['${unknown}'] }] }]) {
        fs.writeFileSync(file, JSON.stringify(bad));
        assert.throws(() => LoadManifest(file, worktree));
    }
    assert.throws(() => Expand('${build}', {}), /Unresolved/);
});
