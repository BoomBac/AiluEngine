import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { CreateEvidenceRun, ResolveOutputDirectory } from "../src/output_paths";

export async function RunOutputPathTests(): Promise<void> {
    const storage_root = path.resolve("daily-user-profile");
    const custom_root = path.resolve("custom-output");
    assert.equal(ResolveOutputDirectory("", storage_root), path.join(storage_root, "outputs"));
    assert.equal(ResolveOutputDirectory("  ", storage_root), path.join(storage_root, "outputs"));
    assert.equal(ResolveOutputDirectory(custom_root, storage_root), custom_root);
    assert.throws(() => ResolveOutputDirectory("relative-output", storage_root), /absolute path/);
    await assert.rejects(CreateEvidenceRun("", "analysis"), /absolute path/);
    await assert.rejects(CreateEvidenceRun("relative-output", "analysis"), /absolute path/);
    // Model an ordinary user profile outside the acceptance drive without writing there.
    const filesystem = require("node:fs/promises") as typeof fs;
    const mkdir = filesystem.mkdir;
    const realpath = filesystem.realpath;
    const created: string[] = [];
    try {
        filesystem.mkdir = (async (file: string) => { created.push(String(file)); return undefined; }) as typeof fs.mkdir;
        filesystem.realpath = (async (file: string) => path.resolve(String(file))) as typeof fs.realpath;
        const run = await CreateEvidenceRun(storage_root, "analysis");
        assert.equal(path.dirname(run), storage_root);
        assert.equal(created[0], storage_root);
        assert.equal(created[1], run);
    } finally { filesystem.mkdir = mkdir; filesystem.realpath = realpath; }
    const evidence = process.env.SHADER_TOOLS_EVIDENCE;
    if (evidence) {
        const output_root = path.join(evidence, "output-paths");
        await fs.mkdir(output_root, {recursive: true});
        const sentinel = path.join(output_root, "existing.txt");
        await fs.writeFile(sentinel, "preserve");
        const runs = await Promise.all([CreateEvidenceRun(output_root, "analysis"), CreateEvidenceRun(output_root, "analysis")]);
        assert.notEqual(runs[0], runs[1]);
        for (const run of runs) assert.equal((await fs.stat(run)).isDirectory(), true);
        assert.equal(await fs.readFile(sentinel, "utf8"), "preserve");
        await assert.rejects(CreateEvidenceRun(sentinel, "analysis"));
    }
    console.log("Output paths passed (default user storage, explicit override, no fixed drive, unique runs, existing files preserved).");
}
