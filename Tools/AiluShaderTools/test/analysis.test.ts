import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { Compile } from "../src/dxc_runner";
import { ParseDxcDump, ReflectBytecode } from "../src/reflection";
import { EnumerateVariants } from "../src/variants";
import { ScanSourceGraph, SourceIncludeEdge } from "../src/source_graph";
import { Analyze, DecodeAnalysisRequest } from "../src/analysis_report";

function AssertAcyclic(edges: SourceIncludeEdge[]): void {
    const active = new Set<string>();
    const visited = new Set<string>();
    const visit = (node: string): void => {
        assert.equal(active.has(node), false, "DAG view must not contain a cycle");
        if (visited.has(node)) return;
        active.add(node);
        for (const edge of edges.filter(item => item.from === node)) if (edge.to) visit(edge.to);
        active.delete(node); visited.add(node);
    };
    for (const edge of edges) visit(edge.from);
}

export async function RunAnalysisTests(): Promise<void> {
    assert.equal(ParseDxcDump("unknown reflection format").status, "unavailable");
    assert.deepEqual(ParseDxcDump("unknown reflection format").resources, []);
    const unbounded = ParseDxcDump("; Resource Bindings:\n; textures texture f32 2d T0 t0,space4 unbounded").resources[0];
    assert.equal(unbounded.count_kind, "unbounded");
    assert.equal(unbounded.raw_count, "unbounded");
    assert.equal(unbounded.count, null);
    const bounded = await EnumerateVariants(Array.from({length: 1000}, (_, index) => ["_", `KEYWORD_${index}`]), 7);
    assert.equal(bounded.theory_count, (2n ** 1000n).toString());
    assert.equal(bounded.enumerated.length, 7);
    assert.equal(bounded.truncated, true);
    const controller = new AbortController();
    const pending = EnumerateVariants(Array.from({length: 16}, (_, index) => ["_", `K${index}`]), 10000, controller.signal);
    setImmediate(() => controller.abort());
    const cancelled = await pending;
    assert.equal(cancelled.cancelled, true);
    assert.equal(cancelled.enumerated.length > 0 && cancelled.enumerated.length < 10000, true, "cancellation must arrive after enumeration started");
    await assert.rejects(EnumerateVariants([["bad-keyword"]], 2));
    await assert.rejects(EnumerateVariants([["A"]], 10001));
    assert.throws(() => DecodeAnalysisRequest({schema: 2}));
    const dxc_path = process.env.SHADER_TOOLS_DXC;
    const evidence = process.env.SHADER_TOOLS_EVIDENCE;
    if (!dxc_path || !evidence) { console.log("Real reflection/report tests NOT_RUN: explicit DXC/evidence required."); return; }
    const directory = path.join(evidence, "analysis-fixtures");
    await fs.mkdir(directory, {recursive: true});
    const source_file = path.join(directory, "reflection.hlsl");
    await fs.writeFile(path.join(directory, "layout.hlsli"),
        "cbuffer Known : register(b2, space3) { float4 tint; float exposure; float3 padding; row_major float4x4 world; };\n");
    await fs.writeFile(path.join(directory, "inactive.hlsli"), '#include "reflection.hlsl"\n');
    await fs.writeFile(source_file, '#include "layout.hlsli"\n#if 0\n#include "inactive.hlsli"\n#include MACRO_HEADER\n#endif\n'
        + "Texture2D<float4> source_texture : register(t4, space1);\nSamplerState linear_sampler : register(s5, space1);\n"
        + "RWStructuredBuffer<float4> target : register(u6, space2);\n[numthreads(1,1,1)] void CSMain(uint3 tid:SV_DispatchThreadID) {"
        + "target[tid.x] = source_texture.SampleLevel(linear_sampler,float2(0.5,0.5),0)*tint*exposure + mul(world,float4(1,2,3,4));}\n");
    const compile = await Compile({dxc_path, source_file, output_root: path.join(directory, "compiled"), entry: "CSMain", profile: "cs_6_6",
        defines: ["FOG"], include_directories: [directory], timeout_ms: 30000});
    assert.equal(compile.status, "SUCCESS", compile.diagnostic_text);
    const reflection = await ReflectBytecode(dxc_path, compile.bytecode!);
    assert.equal(reflection.status, "available", reflection.reason ?? "");
    assert.equal(reflection.resources.length, 4);
    for (const [name, register, space] of [["Known", "b2", 3], ["source_texture", "t4", 1], ["linear_sampler", "s5", 1], ["target", "u6", 2]] as const) {
        const resource = reflection.resources.find(item => item.name === name)!;
        assert.equal(resource.register, register); assert.equal(resource.space, space);
        assert.equal(reflection.dump.split(/\r?\n/)[resource.evidence_line - 1].includes(name), true);
    }
    const known = reflection.cbuffers.find(buffer => buffer.name === "Known")!;
    assert.equal(known.size, 96);
    assert.deepEqual(known.members.map(item => [item.name, item.offset]), [["tint", 0], ["exposure", 16], ["padding", 20], ["world", 32]]);
    assert.equal(known.members.every(member => member.size === null), true, "do not infer member sizes absent from the dump");
    for (const member of known.members) assert.equal(reflection.dump.split(/\r?\n/)[member.evidence_line - 1].includes(member.name), true);
    const graph = await ScanSourceGraph(source_file, await fs.readFile(source_file, "utf8"), [directory]);
    assert.equal(graph.files.length, 3);
    assert.equal(graph.edges.some(edge => edge.cycle), true);
    assert.equal(graph.edges.some(edge => edge.conditions.includes("#if 0")), true);
    AssertAcyclic(graph.edges.filter(edge => edge.to !== null && !edge.cycle));
    const commented = await ScanSourceGraph(source_file, '/*\n#include "not-a-dependency.hlsli"\n*/\n// #include "also-not.hlsli"', [directory]);
    assert.equal(commented.edges.length, 0);
    const unavailable = await ReflectBytecode(dxc_path, path.join(directory, "absent.dxil"));
    assert.equal(unavailable.status, "unavailable");
    assert.equal(unavailable.source.bytecode_sha256, null);
    const request = DecodeAnalysisRequest({schema: 1, source_file, output_root: path.join(directory, "reports"), include_directories: [directory],
        passes: [{name: "</summary><script>alert(1)</script>", groups: [["_", "FOG"], ["_", "DEBUG"]]}, {name: "Second", groups: [["_", "A"]]}],
        variant_budget: 3, compiled_results: [path.join(compile.run_directory, "result.json"), path.join(directory, "missing-result.json")],
        dxc_path, bytecode_file: compile.bytecode});
    const result = await Analyze(request);
    const report = JSON.parse(await fs.readFile(result.json_file, "utf8"));
    assert.equal(report.schema, 1);
    assert.equal(report.reflection.status, "available");
    assert.equal(report.runtime_cache.status, "unavailable");
    assert.equal(report.variants[0].enumeration.theory_count, "4");
    assert.equal(report.variants[0].enumeration.enumerated.length, 3);
    assert.equal(report.variants[1].status, "budget_exhausted");
    assert.equal(report.compiled_variants[0].status, "verified_explicit_compile");
    assert.equal(report.compiled_variants[1].status, "unavailable");
    const html = await fs.readFile(result.html_file, "utf8");
    assert.equal(html.includes("<script>alert(1)</script>"), false);
    assert.equal(html.includes("&lt;script&gt;"), true);
    assert.equal(html.includes("unavailable"), true);
    await fs.writeFile(path.join(evidence, "analysis-fixture-summary.json"), JSON.stringify({schema: 1, bounded, cancelled, result, unavailable}, null, 2));
    console.log("Reflection/include/variant/report fixtures passed (known layout/register evidence, conditional cycle/DAG, huge theory budget, in-flight cancel, unavailable, escaped HTML).");
}
