import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { createHash } from "node:crypto";
import { execFile } from "node:child_process";
import { promisify } from "node:util";
import * as vscode from "vscode";
import { ProvideConservativeLint } from "../src/lint";
import { parseShaderDocument } from "../src/parser";
import { loadSchema } from "../src/schema";
import { GenerateDocumentation, ReadCacheStatistics, WriteCacheStatistics } from "../src/workflow_tools";
import { ExtractSourcePasses } from "../src/metadata_source";
import { Compile } from "../src/dxc_runner";
import { Analyze } from "../src/analysis_report";

export async function RunWorkflowTests(): Promise<void> {
    const schema = loadSchema(path.resolve(__dirname, "../.."));
    const text = "//info begin\n//pass begin::\n//name: Duplicate\n//multi_compile _ FOG\n//multi_compile _ FOG DEBUG\n//pass end::\n"
        + "//pass begin::\n//name: Duplicate\n//pass end::\n//info end";
    const lines = text.split("\n");
    const data = parseShaderDocument({lineCount: lines.length, lineAt: (line: number) => ({text: lines[line]})} as vscode.TextDocument, schema);
    assert.equal(ProvideConservativeLint(data, "off").length, 0);
    assert.equal(ProvideConservativeLint(data, "hint").length, 2);
    assert.equal(ProvideConservativeLint(data, "warning").every(item => item.severity === vscode.DiagnosticSeverity.Warning), true);
    const evidence = process.env.SHADER_TOOLS_EVIDENCE;
    const dxc_path = process.env.SHADER_TOOLS_DXC;
    if (!evidence || !dxc_path) { console.log("Workflow end-to-end tests NOT_RUN: explicit DXC/evidence required."); return; }
    const directory = path.join(evidence, "workflow-fixtures");
    const cache = path.join(directory, "read-only-cache");
    await fs.mkdir(path.join(cache, "nested"), {recursive: true});
    const files = [path.join(cache, "a.dxil"), path.join(cache, "nested/b.unknown"), path.join(cache, "empty")];
    for (const [index, file] of files.entries()) await fs.writeFile(file, Buffer.alloc(index === 2 ? 0 : index + 3, index));
    const HashFiles = async (): Promise<string[]> => Promise.all(files.map(async file => createHash("sha256").update(await fs.readFile(file)).digest("hex")));
    const before = await HashFiles();
    const stats = await ReadCacheStatistics(cache);
    assert.equal(stats.files, 3); assert.equal(stats.logical_bytes, 7); assert.equal(stats.totals_complete, true);
    assert.equal(stats.extensions[".unknown"].logical_bytes, 4);
    const partial = await ReadCacheStatistics(cache, 1);
    assert.equal(partial.status, "partial"); assert.equal(partial.totals_complete, false);
    const missing = await ReadCacheStatistics(path.join(directory, "missing"));
    assert.equal(missing.status, "unavailable"); assert.equal(missing.files, null); assert.equal(missing.logical_bytes, null);
    await assert.rejects(WriteCacheStatistics(cache, path.join(cache, "must-not-create")));
    await assert.rejects(fs.access(path.join(cache, "must-not-create")));
    const cache_report = await WriteCacheStatistics(cache, path.join(directory, "cache-reports"));
    assert.deepEqual(await HashFiles(), before, "cache source files must remain byte-identical");
    const end_to_end = [];
    const root = process.env.SHADER_TOOLS_REPOSITORY_ROOT || path.resolve(__dirname, "../../../..");
    for (const [relative, entry, profile] of [["Engine/Res/Shaders/hlsl/debug.hlsl", "PSMainError", "ps_6_6"],
        ["Engine/Res/Shaders/hlsl/ray_trace/oidn_pack.hlsl", "PackHDR", "cs_6_6"]]) {
        const source_file = path.join(root, relative);
        const source_before = await fs.readFile(source_file);
        const compile = await Compile({dxc_path, source_file, output_root: path.join(directory, "compiled"), entry, profile, defines: [],
            include_directories: [path.join(root, "Engine/Res/Shaders/hlsl")], timeout_ms: 30000, language_version: "2021"});
        assert.equal(compile.status, "SUCCESS", `${relative}: ${compile.diagnostic_text}`);
        const docs = await GenerateDocumentation(source_file, path.join(directory, "docs"));
        const lexical = ExtractSourcePasses(source_before.toString("utf8"));
        const shader_lines = source_before.toString("utf8").split(/\r?\n/);
        const parsed = parseShaderDocument({lineCount: shader_lines.length, lineAt: (line: number) => ({text: shader_lines[line]})} as vscode.TextDocument, schema);
        assert.deepEqual(lexical.map(pass => pass.fields.map(field => [field.key, field.value])),
            parsed.passes.map(pass => pass.fields.map(field => [field.key, field.value])));
        const report = await Analyze({schema: 1, source_file, output_root: path.join(directory, "reports"),
            include_directories: [path.join(root, "Engine/Res/Shaders/hlsl")],
            passes: lexical.map((pass, index) => ({name: pass.fields.find(field => field.key.toLowerCase() === "name")?.value ?? `Pass ${index}`,
                groups: pass.fields.filter(field => field.key === "multi_compile").map(field => field.value.split(/\s+/))})),
            variant_budget: 8, compiled_results: [path.join(compile.run_directory, "result.json")], dxc_path, bytecode_file: compile.bytecode!});
        assert.equal(JSON.parse(await fs.readFile(report.json_file, "utf8")).reflection.status, "available");
        assert.deepEqual(await fs.readFile(source_file), source_before, "existing shader source must remain unchanged");
        end_to_end.push({source_file, compile_result: path.join(compile.run_directory, "result.json"), docs, json_report: report.json_file, html_report: report.html_file});
    }
    const request_file = path.join(directory, "docs-request.json");
    await fs.writeFile(request_file, JSON.stringify({schema: 1, source_file: end_to_end[0].source_file, output_root: path.join(directory, "cli-docs")}));
    const cli = JSON.parse((await promisify(execFile)(process.execPath, [path.resolve(__dirname, "../src/workflow_cli.js"), "docs", `@${request_file}`], {windowsHide: true})).stdout);
    assert.equal((await fs.readFile(cli.markdown_file, "utf8")).includes("shader_error"), true);
    const cache_request = path.join(directory, "cache-request.json");
    await fs.writeFile(cache_request, JSON.stringify({schema: 1, cache_directory: cache, output_root: path.join(directory, "cli-cache")}));
    const cache_cli = JSON.parse((await promisify(execFile)(process.execPath,
        [path.resolve(__dirname, "../src/workflow_cli.js"), "cache", `@${cache_request}`], {windowsHide: true})).stdout);
    assert.equal(cache_cli.status, "available");
    await fs.writeFile(cache_request, JSON.stringify({schema: 1, cache_directory: path.join(directory, "missing"), output_root: path.join(directory, "cli-cache")}));
    await assert.rejects(promisify(execFile)(process.execPath,
        [path.resolve(__dirname, "../src/workflow_cli.js"), "cache", `@${cache_request}`], {windowsHide: true}), (error: {code?: number}) => error.code === 1);
    await fs.writeFile(path.join(evidence, "workflow-fixture-summary.json"), JSON.stringify({schema: 1, stats, partial, missing, cache_report, end_to_end, cli, cache_cli}, null, 2));
    console.log("Workflow fixtures passed (configurable lint, docs CLI, read-only cache/hash/limits/unavailable, existing graphics+compute Shader compile/report/docs).");
}
