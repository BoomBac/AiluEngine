import { spawn } from "node:child_process";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { createHash, randomUUID } from "node:crypto";

export interface CompileRequest {
    dxc_path: string;
    source_file: string;
    output_root: string;
    entry: string;
    profile: string;
    defines: string[];
    include_directories: string[];
    timeout_ms: number;
    language_version?: string;
}

export interface CompilerDiagnostic {
    file: string;
    line: number;
    column: number;
    severity: "error" | "warning" | "note";
    message: string;
}

export interface CompileResult {
    schema: 1;
    status: "SUCCESS" | "FAILED" | "CANCELLED" | "TIMEOUT";
    exit_code: number | null;
    started: boolean;
    command: string;
    response_file: string;
    run_directory: string;
    bytecode: string | null;
    diagnostics: CompilerDiagnostic[];
    stdout: string;
    stderr: string;
    diagnostic_text: string;
    runtime_equivalence: false;
    response_format: "ailu-shader-compile-request-v1";
    source_sha256: string | null;
    bytecode_sha256: string | null;
}

export function ParseDxcDiagnostics(text: string, cwd: string): CompilerDiagnostic[] {
    const result: CompilerDiagnostic[] = [];
    for (const line of text.split(/\r?\n/)) {
        const match = /^(.*):(\d+):(\d+):\s*(error|warning|note):\s*(.*)$/.exec(line)
            ?? /^(.*)\((\d+),(\d+)\):\s*(error|warning|note)(?:\s+[^:]+)?:\s*(.*)$/.exec(line);
        if (match)
            result.push({file: path.resolve(cwd, match[1]), line: Number(match[2]), column: Number(match[3]),
                severity: match[4] as CompilerDiagnostic["severity"], message: match[5]});
    }
    return result;
}

export function QuoteResponse(value: string): string {
    if (/[\r\n\0]/.test(value))
        throw new Error("Response arguments cannot contain newline or NUL.");
    return `"${value.replace(/(\\*)"/g, '$1$1\\"').replace(/(\\+)$/, "$1$1")}"`;
}

export async function Compile(request: CompileRequest, signal?: AbortSignal, on_started?: (pid: number) => void): Promise<CompileResult> {
    for (const file of [request.dxc_path, request.source_file, request.output_root, ...request.include_directories]) {
        if (!path.isAbsolute(file)) throw new Error(`Explicit absolute path required: ${file}`);
        QuoteResponse(file);
    }
    if (!/^[A-Za-z_]\w*$/.test(request.entry) || !/^(vs|ps|cs|gs|hs|ds)_6_[0-9]$/.test(request.profile))
        throw new Error("An explicit entry and supported DXC shader-model 6 profile are required.");
    if (!Number.isFinite(request.timeout_ms) || request.timeout_ms <= 0 || request.timeout_ms > 600000)
        throw new Error("timeout_ms must be in (0, 600000].");
    if (request.defines.some(define => !/^[A-Za-z_]\w*(?:=[^\r\n\0]*)?$/.test(define)))
        throw new Error("Invalid explicit define.");
    if (request.language_version !== undefined && !["2016", "2017", "2018", "2021"].includes(request.language_version))
        throw new Error("Unsupported explicit HLSL language version.");
    const evidence_root = path.resolve("F:/AiluEngine/TestArtifacts");
    const output_root = path.resolve(request.output_root);
    if (!output_root.toLowerCase().startsWith(evidence_root.toLowerCase() + path.sep))
        throw new Error("Compiler output must be under an explicit task directory in F:/AiluEngine/TestArtifacts.");
    await fs.mkdir(output_root, {recursive: true});
    const physical_root = await fs.realpath(output_root);
    if (!physical_root.toLowerCase().startsWith((await fs.realpath(evidence_root)).toLowerCase() + path.sep))
        throw new Error("Compiler output resolves outside TestArtifacts.");
    await fs.access(request.dxc_path);
    await fs.access(request.source_file);
    const source_before = createHash("sha256").update(await fs.readFile(request.source_file)).digest("hex");
    const run_directory = path.join(physical_root, `compile-${randomUUID()}`);
    await fs.mkdir(run_directory);
    const bytecode = path.join(run_directory, "shader.dxil");
    const diagnostic_file = path.join(run_directory, "diagnostics.log");
    const response_file = path.join(run_directory, "request.json");
    const args = [request.source_file, "-E", request.entry, "-T", request.profile, "-Fo", bytecode, "-Fe", diagnostic_file, "-encoding", "utf8",
        ...request.defines.flatMap(define => ["-D", define]), ...request.include_directories.flatMap(directory => ["-I", directory]),
        ...(request.language_version ? ["-HV", request.language_version] : [])];
    await fs.writeFile(path.join(run_directory, "arguments.json"), JSON.stringify(args, null, 2));
    await fs.writeFile(response_file, JSON.stringify({schema: 1, ...request}, null, 2));
    const process_result = await new Promise<{status: CompileResult["status"]; exit_code: number | null; started: boolean; stdout: string; stderr: string}>(resolve => {
        if (signal?.aborted) { resolve({status: "CANCELLED", exit_code: null, started: false, stdout: "", stderr: "Cancelled before launch."}); return; }
        let status: CompileResult["status"] = "FAILED";
        let stdout = "";
        let stderr = "";
        let stopped = false;
        let started = false;
        // DXC 1.7 does not expand native @files. Our CLI expands its versioned JSON request and passes argv without a shell.
        const child = spawn(request.dxc_path, args, {cwd: path.dirname(request.source_file), windowsHide: true, shell: false});
        child.on("spawn", () => { started = true; if (child.pid !== undefined) on_started?.(child.pid); });
        const stop = (reason: CompileResult["status"]): void => { if (!stopped) { stopped = true; status = reason; child.kill(); } };
        const timer = setTimeout(() => stop("TIMEOUT"), request.timeout_ms);
        const cancel = (): void => stop("CANCELLED");
        signal?.addEventListener("abort", cancel, {once: true});
        const append = (target: "stdout" | "stderr", chunk: string): void => {
            if (target === "stdout") stdout += chunk; else stderr += chunk;
            if (stdout.length + stderr.length > 4 * 1024 * 1024) stop("FAILED");
        };
        child.stdout.setEncoding("utf8").on("data", chunk => append("stdout", chunk));
        child.stderr.setEncoding("utf8").on("data", chunk => append("stderr", chunk));
        child.on("error", error => { stderr += error.message; });
        child.on("close", code => {
            clearTimeout(timer);
            signal?.removeEventListener("abort", cancel);
            resolve({status: stopped ? status : code === 0 ? "SUCCESS" : "FAILED", exit_code: code, started, stdout, stderr});
        });
        if (signal?.aborted) cancel();
    });
    let successful_bytecode: string | null = null;
    if (process_result.status === "SUCCESS") {
        try { if ((await fs.stat(bytecode)).size > 0) successful_bytecode = bytecode; } catch { /* A zero exit without an object is a failure. */ }
        if (!successful_bytecode) process_result.status = "FAILED";
    }
    if (!successful_bytecode) await fs.rm(bytecode, {force: true});
    const psQuote = (value: string): string => `'${value.replace(/'/g, "''")}'`;
    // Native Windows console diagnostics may use ACP. -Fe writes the explicit UTF-8 diagnostic artifact used for navigation.
    let diagnostic_text = "";
    try { diagnostic_text = await fs.readFile(diagnostic_file, "utf8"); } catch { /* Launch/cancellation can precede diagnostic-file creation. */ }
    let source_after: string | null = null;
    try { source_after = createHash("sha256").update(await fs.readFile(request.source_file)).digest("hex"); } catch { /* A removed source has unknown provenance. */ }
    const result: CompileResult = {schema: 1, ...process_result, command: `& ${[request.dxc_path, ...args].map(psQuote).join(" ")}`,
        response_file, run_directory, bytecode: successful_bytecode,
        diagnostics: ParseDxcDiagnostics(diagnostic_text || `${process_result.stdout}\n${process_result.stderr}`, path.dirname(request.source_file)),
        diagnostic_text, runtime_equivalence: false,
        response_format: "ailu-shader-compile-request-v1", source_sha256: source_before === source_after ? source_before : null,
        bytecode_sha256: successful_bytecode ? createHash("sha256").update(await fs.readFile(successful_bytecode)).digest("hex") : null};
    await Promise.all([fs.writeFile(path.join(run_directory, "stdout.log"), result.stdout), fs.writeFile(path.join(run_directory, "stderr.log"), result.stderr),
        fs.writeFile(path.join(run_directory, "result.json"), JSON.stringify(result, null, 2))]);
    return result;
}
