import * as fs from "node:fs/promises";
import * as path from "node:path";
import { createHash, randomUUID } from "node:crypto";
import { ScanSourceGraph } from "./source_graph";
import { EnumerateVariants } from "./variants";
import { ReflectBytecode } from "./reflection";
import { DecodeRequest } from "./compiler_cli";
import { CompileResult } from "./dxc_runner";

export interface AnalysisRequest {
    schema: 1;
    source_file: string;
    output_root: string;
    include_directories: string[];
    passes: {name: string; groups: string[][]}[];
    variant_budget: number;
    compiled_results: string[];
    dxc_path?: string;
    bytecode_file?: string;
}

const Hash = (data: string | Buffer): string => createHash("sha256").update(data).digest("hex");
export const EscapeHtml = (value: unknown): string => String(value ?? "unavailable").replace(/[&<>"']/g,
    character => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[character]!));

export function DecodeAnalysisRequest(value: unknown): AnalysisRequest {
    if (!value || typeof value !== "object") throw new Error("Analysis request must be an object.");
    const request = value as Record<string, unknown>;
    if (request.schema !== 1) throw new Error("Unsupported or missing analysis request schema; expected 1.");
    for (const key of ["source_file", "output_root"])
        if (typeof request[key] !== "string" || !path.isAbsolute(request[key])) throw new Error(`Explicit absolute ${key} required.`);
    for (const key of ["include_directories", "compiled_results"])
        if (!Array.isArray(request[key]) || request[key].some((item: unknown) => typeof item !== "string" || !path.isAbsolute(item)))
            throw new Error(`${key} must be an array of explicit absolute paths.`);
    if (!Number.isInteger(request.variant_budget) || Number(request.variant_budget) < 1 || Number(request.variant_budget) > 10000)
        throw new Error("variant_budget must be in [1, 10000].");
    if (!Array.isArray(request.passes) || request.passes.length > 256 || request.passes.some((pass: unknown) => {
        if (!pass || typeof pass !== "object") return true;
        const item = pass as {name?: unknown; groups?: unknown};
        return typeof item.name !== "string" || !Array.isArray(item.groups) || item.groups.some(group => !Array.isArray(group)
            || group.some((keyword: unknown) => typeof keyword !== "string"));
    })) throw new Error("passes must contain name/string keyword groups (maximum 256 passes).");
    for (const key of ["dxc_path", "bytecode_file"])
        if (request[key] !== undefined && (typeof request[key] !== "string" || !path.isAbsolute(request[key])))
            throw new Error(`${key} must be an explicit absolute path when provided.`);
    return request as unknown as AnalysisRequest;
}

export async function Analyze(request: AnalysisRequest, signal?: AbortSignal): Promise<{json_file: string; html_file: string; report: object}> {
    const root = path.resolve("F:/AiluEngine/TestArtifacts");
    if (!path.resolve(request.output_root).toLowerCase().startsWith(root.toLowerCase() + path.sep)) throw new Error("Analysis output must be in task TestArtifacts.");
    await fs.mkdir(request.output_root, {recursive: true});
    const physical = await fs.realpath(request.output_root);
    if (!physical.toLowerCase().startsWith((await fs.realpath(root)).toLowerCase() + path.sep)) throw new Error("Analysis output resolves outside TestArtifacts.");
    const run_directory = path.join(physical, `analysis-${randomUUID()}`);
    await fs.mkdir(run_directory);
    const source_bytes = await fs.readFile(request.source_file);
    const graph = await ScanSourceGraph(request.source_file, source_bytes.toString("utf8"), request.include_directories,
        undefined, signal ? {get isCancellationRequested() { return signal.aborted; }} : undefined);
    const variants = [];
    let remaining_budget = request.variant_budget;
    for (const pass of request.passes) {
        if (remaining_budget === 0 || signal?.aborted) {
            variants.push({name: pass.name, status: signal?.aborted ? "cancelled" : "budget_exhausted", enumeration: null});
            continue;
        }
        const enumeration = await EnumerateVariants(pass.groups, remaining_budget, signal);
        remaining_budget -= enumeration.enumerated.length;
        variants.push({name: pass.name, status: "source_theory_only", enumeration});
    }
    const compiled_variants: object[] = [];
    for (const result_file of request.compiled_results) {
        try {
            const result = JSON.parse(await fs.readFile(result_file, "utf8")) as CompileResult;
            const compile_request = DecodeRequest(JSON.parse(await fs.readFile(result.response_file, "utf8")));
            if (result.schema !== 1 || result.status !== "SUCCESS" || !result.bytecode || !result.source_sha256 || !result.bytecode_sha256
                || path.resolve(compile_request.source_file).toLowerCase() !== path.resolve(request.source_file).toLowerCase()
                || result.source_sha256 !== Hash(source_bytes) || result.bytecode_sha256 !== Hash(await fs.readFile(result.bytecode)))
                throw new Error("Successful current-source and bytecode hashes could not be verified.");
            compiled_variants.push({status: "verified_explicit_compile", evidence: result_file, entry: compile_request.entry, profile: compile_request.profile,
                defines: compile_request.defines, source_sha256: result.source_sha256, bytecode_sha256: result.bytecode_sha256,
                provenance_scope: "root source and bytecode only; include revisions and runtime variant equivalence unavailable"});
        } catch (error) { compiled_variants.push({status: "unavailable", evidence: result_file, reason: String(error)}); }
    }
    const reflected = request.dxc_path && request.bytecode_file ? await ReflectBytecode(request.dxc_path, request.bytecode_file, signal) : null;
    const dump_file = reflected?.dump ? path.join(run_directory, "reflection.dump.txt") : null;
    if (dump_file) await fs.writeFile(dump_file, reflected!.dump);
    const {dump: _dump, ...reflection} = reflected ?? {dump: "", status: "unavailable", reason: "Explicit dxc_path and bytecode_file are required."};
    const report = {schema: 1, status: signal?.aborted ? "cancelled" : "complete", source: {file: request.source_file, sha256: Hash(source_bytes)},
        dependencies: {semantics: "lexical source include graph; branches/guards not evaluated", files: graph.files.map(file => ({file: file.file, sha256: Hash(file.text)})),
            edges: graph.edges, dag_edges: graph.edges.filter(edge => edge.to !== null && !edge.cycle), issues: graph.issues, cancelled: graph.cancelled},
        variants, variant_budget: request.variant_budget, compiled_variants,
        reflection: {...reflection, dump_file, association: "explicit bytecode input; not assumed to correspond to the source graph",
            offset_semantics: "Raw DXC dump declaration-scope offsets; nested layout inference and omitted sizes unavailable."},
        runtime_cache: {status: "unavailable", reason: "No approved runtime cache exporter consumed; no Engine cache is scanned or modified."}, runtime_equivalence: false};
    const table = (headers: string[], rows: unknown[][]): string => `<table><thead><tr>${headers.map(value => `<th>${EscapeHtml(value)}</th>`).join("")}</tr></thead><tbody>`
        + rows.map(row => `<tr>${row.map(value => `<td>${EscapeHtml(value)}</td>`).join("")}</tr>`).join("") + "</tbody></table>";
    const html = "<!doctype html><html lang=en><meta charset=utf-8><title>Shader diagnostics</title><style>body{font:15px system-ui;margin:32px;color:#202020}"
        + "table{border-collapse:collapse;width:100%;margin:12px 0}td,th{border:1px solid #bbb;padding:6px;text-align:left}pre{white-space:pre-wrap;overflow-wrap:anywhere}"
        + "h2{margin-top:28px}</style><h1>Shader diagnostics</h1><p>Explicit source diagnostics. Runtime equivalence: unsupported.</p><p>"
        + EscapeHtml(request.source_file) + "</p><h2>Reflection</h2><p>" + EscapeHtml(reflection.status) + ": " + EscapeHtml(reflection.reason)
        + "</p><p>Offsets are raw DXC dump declaration-scope values. Nested layout inference and omitted sizes are unavailable.</p>"
        + (reflected ? table(["Name", "Type", "Register", "Space", "Count", "Dump line"], reflected.resources.map(item =>
            [item.name, item.type, item.register, item.space, item.count_kind === "unbounded" ? "unbounded" : item.count, item.evidence_line]))
            + reflected.cbuffers.map(buffer => `<h3>${EscapeHtml(buffer.name)} — size ${EscapeHtml(buffer.size)}</h3>`
                + table(["Member", "Type", "Offset", "Size", "Dump line"], buffer.members.map(item =>
                    [item.name, item.type, item.offset, item.size, item.evidence_line]))).join("") : "<p>unavailable</p>")
        + "<h2>Source include graph</h2><p>Cycle back-edges are listed; DAG view excludes those edges. Conditional branches are not evaluated.</p>"
        + table(["From", "To / spelling", "Line", "Conditions", "Cycle"], graph.edges.map(edge =>
            [edge.from, edge.to ?? `unavailable: ${edge.spelling}`, edge.line, edge.conditions.join(" / "), edge.cycle]))
        + "<h2>Theoretical variants</h2>" + variants.map(pass => `<details><summary>${EscapeHtml(pass.name)}</summary><pre>${EscapeHtml(JSON.stringify(pass, null, 2))}</pre></details>`).join("")
        + "<h2>Actual explicit compilations</h2><pre>" + EscapeHtml(JSON.stringify(compiled_variants, null, 2))
        + "</pre><h2>Runtime cache</h2><p>unavailable; no runtime cache format guessed.</p></html>";
    const json_file = path.join(run_directory, "report.json");
    const html_file = path.join(run_directory, "report.html");
    await Promise.all([fs.writeFile(json_file, JSON.stringify(report, null, 2)), fs.writeFile(html_file, html),
        fs.writeFile(path.join(run_directory, "request.json"), JSON.stringify(request, null, 2))]);
    return {json_file, html_file, report};
}
