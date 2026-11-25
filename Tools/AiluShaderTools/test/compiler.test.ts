import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { Compile, CompileRequest, ParseDxcDiagnostics, QuoteResponse } from "../src/dxc_runner";
import { DecodeRequest } from "../src/compiler_cli";
import { execFile } from "node:child_process";
import { promisify } from "node:util";

export async function RunCompilerTests(): Promise<void> {
    assert.equal(ParseDxcDiagnostics("C:\\shader 目录\\bad.hlsl:4:8: error: broken", ".")[0].line, 4);
    assert.equal(ParseDxcDiagnostics("bad.hlsl(2,3): warning X123: test", ".")[0].column, 3);
    assert.throws(() => QuoteResponse("bad\nargument"));
    assert.throws(() => DecodeRequest({}));
    assert.throws(() => DecodeRequest({schema: 2}));
    assert.throws(() => DecodeRequest({schema: 1, dxc_path: "x", source_file: "x", output_root: "x", entry: "x", profile: "x", defines: [1]}));
    const dxc_path = process.env.SHADER_TOOLS_DXC;
    const evidence_root = process.env.SHADER_TOOLS_EVIDENCE;
    if (!dxc_path || !evidence_root) {
        console.log("Real DXC tests NOT_RUN: set SHADER_TOOLS_DXC and SHADER_TOOLS_EVIDENCE (acceptance runner does this explicitly).");
        return;
    }
    const directory = path.join(evidence_root, "着色器 fixtures with spaces");
    await fs.mkdir(directory, {recursive: true});
    const file = path.join(directory, "shader 测试.hlsl");
    await fs.writeFile(path.join(directory, "common.hlsli"), "#define VALUE 0.5\n");
    await fs.writeFile(file, '#include "common.hlsli"\n#ifndef EXPLICIT_DEFINE\n#error missing explicit define\n#endif\n'
        + "float4 VSMain(float4 p : POSITION) : SV_Position { return p; }\n"
        + "float4 PSMain() : SV_Target { return VALUE; }\n[numthreads(1,1,1)] void CSMain() {}\n");
    const request: CompileRequest = {dxc_path, source_file: file, output_root: path.join(evidence_root, "compiler"),
        entry: "VSMain", profile: "vs_6_6", defines: ["EXPLICIT_DEFINE=1"], include_directories: [directory], timeout_ms: 30000};
    const results = [];
    for (const [entry, profile] of [["VSMain", "vs_6_6"], ["PSMain", "ps_6_6"], ["CSMain", "cs_6_6"]]) {
        const result = await Compile({...request, entry, profile});
        assert.equal(result.status, "SUCCESS", result.stderr);
        assert.equal(result.exit_code, 0);
        assert.equal((await fs.stat(result.bytecode!)).size > 0, true);
        assert.equal(result.runtime_equivalence, false);
        results.push(result);
    }
    const bad_file = path.join(directory, "syntax 错误.hlsl");
    await fs.writeFile(bad_file, "float4 PSMain() : SV_Target { return unknown_symbol; }\n");
    const bad = await Compile({...request, source_file: bad_file, entry: "PSMain", profile: "ps_6_6"});
    assert.equal(bad.status, "FAILED");
    assert.notEqual(bad.exit_code, 0);
    assert.equal(bad.bytecode, null);
    assert.equal(bad.diagnostics.some(item => item.file === bad_file && item.line === 1 && item.column > 0), true);
    await fs.writeFile(bad_file, '#include "absent.hlsli"\nfloat4 PSMain() : SV_Target {return 0;}');
    const missing = await Compile({...request, source_file: bad_file, entry: "PSMain", profile: "ps_6_6"});
    assert.equal(missing.status, "FAILED");
    assert.equal(missing.bytecode, null);
    const controller = new AbortController();
    controller.abort();
    const cancelled = await Compile(request, controller.signal);
    assert.equal(cancelled.status, "CANCELLED");
    assert.equal(cancelled.bytecode, null);
    assert.equal(cancelled.started, false);
    const timed_out = await Compile({...request, timeout_ms: 0.001});
    assert.equal(timed_out.status, "TIMEOUT");
    assert.equal(timed_out.bytecode, null);
    const in_flight = new AbortController();
    const slow_file = path.join(directory, "cancellable.hlsl");
    await fs.writeFile(slow_file, Array.from({length: 30000}, (_, index) => `float Function${index}(float x) { return x * 0.9 + 1; }`).join("\n")
        + "\nfloat4 VSMain(float4 p:POSITION):SV_Position{return p;}");
    const pending = Compile({...request, source_file: slow_file}, in_flight.signal);
    setTimeout(() => in_flight.abort(), 20);
    const cancelled_in_flight = await pending;
    assert.equal(cancelled_in_flight.status, "CANCELLED");
    assert.equal(cancelled_in_flight.bytecode, null);
    assert.equal(cancelled_in_flight.started, true, "in-flight cancellation must actually launch the owned DXC child");
    const replay = JSON.parse((await promisify(execFile)(process.execPath,
        [path.resolve(__dirname, "../src/compiler_cli.js"), `@${results[0].response_file}`], {windowsHide: true})).stdout);
    assert.equal(replay.status, "SUCCESS");
    assert.notEqual(replay.run_directory, results[0].run_directory);
    for (const [index, value] of [{...request}, {schema: 2, ...request}, {schema: 1, ...request, defines: [1]}].entries()) {
        const invalid_request = path.join(evidence_root, `invalid-request-${index}.json`);
        await fs.writeFile(invalid_request, JSON.stringify(value));
        await assert.rejects(promisify(execFile)(process.execPath,
            [path.resolve(__dirname, "../src/compiler_cli.js"), `@${invalid_request}`], {windowsHide: true}), (error: {code?: number}) => error.code === 2);
    }
    await assert.rejects(Compile({...request, entry: ""}));
    await assert.rejects(Compile({...request, output_root: path.resolve("Engine/Res")}));
    await assert.rejects(Compile({...request, dxc_path: path.join(directory, "missing.exe")}));
    await fs.writeFile(path.join(evidence_root, "compiler-fixture-summary.json"), JSON.stringify(
        {schema: 1, results, bad, missing, cancelled, cancelled_in_flight, timed_out, replay}, null, 2));
    console.log("Real DXC fixtures passed (VS/PS/CS, syntax/missing include, Unicode/spaces, exits, cancellation, timeout, output isolation).");
}
