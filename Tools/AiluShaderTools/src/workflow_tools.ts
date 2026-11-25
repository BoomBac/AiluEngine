import * as fs from "node:fs/promises";
import * as path from "node:path";
import { createHash } from "node:crypto";
import { ExtractSourcePasses } from "./metadata_source";
import { CreateEvidenceRun } from "./output_paths";

export async function GenerateDocumentation(source_file: string, output_root: string): Promise<{markdown_file: string; json_file: string}> {
    if (!path.isAbsolute(source_file)) throw new Error("Explicit absolute shader source required.");
    const source = await fs.readFile(source_file);
    const passes = ExtractSourcePasses(source.toString("utf8"));
    const Escape = (value: string): string => value.replace(/[&<>]/g, character => ({"&": "&amp;", "<": "&lt;", ">": "&gt;"}[character]!))
        .replace(/\|/g, "\\|").replace(/[\r\n]/g, " ");
    const document = {schema: 1, source_file, source_sha256: createHash("sha256").update(source).digest("hex"),
        semantics: "Lexical pass metadata documentation; not compiler validation or runtime reflection.", passes};
    const markdown = `# Shader metadata\n\nSource: ${Escape(source_file)}\n\n${document.semantics}\n\n`
        + (passes.length ? passes.map((pass, index) => `## ${Escape(pass.fields.find(field => field.key.toLowerCase() === "name")?.value ?? `Pass ${index + 1}`)}\n\n`
            + `Source lines: ${pass.begin_line + 1}–${pass.end_line === null ? "unclosed" : pass.end_line + 1}\n\n| Field | Value | Source line |\n|---|---|---|\n`
            + pass.fields.map(field => `| ${Escape(field.key)} | ${Escape(field.value)} | ${field.line + 1} |`).join("\n") + "\n").join("\n") : "No pass metadata found.\n");
    const run_directory = await CreateEvidenceRun(output_root, "documentation");
    const markdown_file = path.join(run_directory, "shader.md");
    const json_file = path.join(run_directory, "shader.json");
    await Promise.all([fs.writeFile(markdown_file, markdown), fs.writeFile(json_file, JSON.stringify(document, null, 2))]);
    return {markdown_file, json_file};
}

export interface CacheStatistics {
    schema: 1;
    status: "available" | "partial" | "unavailable" | "cancelled";
    root: string;
    files: number | null;
    logical_bytes: number | null;
    totals_complete: boolean;
    extensions: Record<string, {files: number; logical_bytes: number}>;
    issues: string[];
    limit: number;
    interpretation: "directory metadata only; no runtime cache format or disk allocation inferred";
}

export async function ReadCacheStatistics(root: string, limit = 100000, signal?: AbortSignal): Promise<CacheStatistics> {
    if (!path.isAbsolute(root) || !Number.isInteger(limit) || limit < 1 || limit > 1000000)
        throw new Error("Explicit absolute cache root and integer limit [1, 1000000] required.");
    const result: CacheStatistics = {schema: 1, status: "available", root, files: 0, logical_bytes: 0, extensions: {}, issues: [], limit,
        totals_complete: true, interpretation: "directory metadata only; no runtime cache format or disk allocation inferred"};
    try {
        const info = await fs.lstat(root);
        if (!info.isDirectory() || info.isSymbolicLink()) throw new Error("Cache root must be a physical directory; links are not followed.");
        const directories = [root];
        let scanned_entries = 0;
        const entry_limit = Math.min(1000000, Math.max(1000, limit * 4));
        while (directories.length && result.files! < limit && scanned_entries < entry_limit && !signal?.aborted) {
            const directory = directories.pop()!;
            let entries;
            try { entries = await fs.readdir(directory, {withFileTypes: true}); } catch (error) { result.issues.push(String(error)); continue; }
            for (const entry of entries) {
                if (signal?.aborted || result.files! >= limit || scanned_entries >= entry_limit) break;
                ++scanned_entries;
                const file = path.join(directory, entry.name);
                try {
                    const stat = await fs.lstat(file);
                    if (stat.isSymbolicLink()) { result.issues.push(`Skipped link: ${file}`); continue; }
                    if (stat.isDirectory()) { directories.push(file); continue; }
                    if (!stat.isFile()) continue;
                    result.files = result.files! + 1; result.logical_bytes = result.logical_bytes! + stat.size;
                    const extension = path.extname(entry.name).toLowerCase() || "<no extension>";
                    const group = result.extensions[extension] ??= {files: 0, logical_bytes: 0};
                    ++group.files; group.logical_bytes += stat.size;
                } catch (error) { result.issues.push(String(error)); }
            }
        }
        if (result.files! >= limit || scanned_entries >= entry_limit) result.issues.push(`Scan budget reached (${limit} files / ${entry_limit} entries); totals may be incomplete.`);
        if (signal?.aborted) result.status = "cancelled";
        else if (result.issues.length) result.status = "partial";
        result.totals_complete = result.status === "available";
    } catch (error) { result.status = "unavailable"; result.files = null; result.logical_bytes = null; result.totals_complete = false; result.issues.push(String(error)); }
    return result;
}

export async function WriteCacheStatistics(cache_directory: string, output_root: string, limit = 100000, signal?: AbortSignal): Promise<string> {
    const IsInside = (candidate: string, parent: string): boolean => {
        const relative = path.relative(path.resolve(parent), path.resolve(candidate));
        return relative === "" || (!relative.startsWith(".." + path.sep) && relative !== ".." && !path.isAbsolute(relative));
    };
    if (IsInside(output_root, cache_directory) || IsInside(cache_directory, output_root)) throw new Error("Cache input and report output must not overlap.");
    // Resolve the nearest existing output ancestor before creating anything, so an alias cannot write inside the cache input.
    let ancestor = path.resolve(output_root);
    const tail: string[] = [];
    while (true) {
        try { ancestor = await fs.realpath(ancestor); break; } catch {
            const parent = path.dirname(ancestor);
            if (parent === ancestor) throw new Error("Output ancestor unavailable.");
            tail.unshift(path.basename(ancestor)); ancestor = parent;
        }
    }
    let cache_physical = cache_directory;
    try { cache_physical = await fs.realpath(cache_directory); } catch { /* The read-only scan will report unavailable. */ }
    const output_physical = path.join(ancestor, ...tail);
    if (IsInside(output_physical, cache_physical) || IsInside(cache_physical, output_physical)) throw new Error("Cache input and resolved output overlap.");
    const result = await ReadCacheStatistics(cache_directory, limit, signal);
    const run_directory = await CreateEvidenceRun(output_root, "cache-statistics");
    const report_file = path.join(run_directory, "cache-statistics.json");
    await fs.writeFile(report_file, JSON.stringify(result, null, 2));
    return report_file;
}
