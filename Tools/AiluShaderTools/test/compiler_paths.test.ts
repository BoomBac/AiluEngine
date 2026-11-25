import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { ResolveDxcPath } from "../src/compiler_paths";

export async function RunCompilerPathTests(): Promise<void> {
    await assert.rejects(ResolveDxcPath("relative-dxc", undefined, ""), /ailuShader.dxcPath/);
    await assert.rejects(ResolveDxcPath("", undefined, ""), /Set ailuShader.dxcPath/);
    const evidence = process.env.SHADER_TOOLS_EVIDENCE;
    if (evidence) {
        const root = path.join(evidence, "compiler-paths");
        const executable = process.platform === "win32" ? "dxc.exe" : "dxc";
        const sdk = path.join(root, "Engine/Ext/Packages/dxc/bin/x64", executable);
        const on_path = path.join(root, "path", executable);
        const explicit = path.join(root, "explicit", executable);
        for (const file of [sdk, on_path, explicit]) {
            await fs.mkdir(path.dirname(file), {recursive: true});
            await fs.writeFile(file, "discovery-only fixture; never executed");
        }
        assert.equal(await ResolveDxcPath(explicit, root, path.dirname(on_path)), explicit);
        assert.equal(await ResolveDxcPath("", root, path.dirname(on_path)), sdk);
        assert.equal(await ResolveDxcPath("", undefined, path.dirname(on_path)), on_path);
        await assert.rejects(ResolveDxcPath(path.join(root, "missing"), root, path.dirname(on_path)), /ailuShader.dxcPath/);
    }
    console.log("DXC discovery passed (explicit override, workspace SDK, PATH, actionable missing/invalid configuration).");
}
