import * as path from "node:path";
import * as fs from "node:fs/promises";

export interface SourceIncludeEdge {
    from: string;
    to: string | null;
    spelling: string;
    line: number;
    conditions: string[];
    cycle: boolean;
}

export interface SourceGraph {
    files: {file: string; text: string}[];
    edges: SourceIncludeEdge[];
    issues: {line: number; message: string}[];
    cancelled: boolean;
}

export function MaskComments(text: string): string {
    let result = "";
    let block = false;
    let quote = "";
    for (let index = 0; index < text.length; ++index) {
        const character = text[index];
        if (block) {
            if (character === "*" && text[index + 1] === "/") { result += "  "; ++index; block = false; }
            else result += character === "\n" || character === "\r" ? character : " ";
        } else if (quote) {
            result += character;
            if (character === "\\" && index + 1 < text.length) result += text[++index];
            else if (character === quote) quote = "";
        } else if (character === '"' || character === "'") { quote = character; result += character; }
        else if (character === "/" && text[index + 1] === "*") { block = true; result += "  "; ++index; }
        else if (character === "/" && text[index + 1] === "/") {
            while (index < text.length && text[index] !== "\n" && text[index] !== "\r") { result += " "; ++index; }
            --index;
        } else result += character;
    }
    return result;
}

// Lexical source navigation, never a compiler dependency closure: all conditional branches remain explicit.
export async function ScanSourceGraph(root_file: string, root_text: string, include_directories: string[] = [],
    load_text = (file: string): Promise<string> => fs.readFile(file, "utf8"),
    token?: {readonly isCancellationRequested: boolean}, max_files = 256, max_depth = 64): Promise<SourceGraph> {
    const files: SourceGraph["files"] = [];
    const edges: SourceIncludeEdge[] = [];
    const issues: SourceGraph["issues"] = [];
    const visited = new Set<string>();
    const active = new Set<string>();
    const keyOf = (file: string): string => process.platform === "win32" ? path.resolve(file).toLowerCase() : path.resolve(file);
    const visit = async (file: string, text: string, depth: number, root_line: number): Promise<void> => {
        if (token?.isCancellationRequested) return;
        const key = keyOf(file);
        visited.add(key); active.add(key); files.push({file, text});
        const conditions: string[] = [];
        const lines = MaskComments(text).split(/\r?\n/);
        for (let line = 0; line < lines.length; ++line) {
            if (line % 64 === 0) await new Promise<void>(resolve => setImmediate(resolve));
            if (token?.isCancellationRequested) break;
            const directive = /^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)/.exec(lines[line]);
            if (directive) {
                if (["if", "ifdef", "ifndef"].includes(directive[1])) conditions.push(directive[0].trim());
                else if (directive[1] === "endif") conditions.pop();
                else if (conditions.length) conditions[conditions.length - 1] = directive[0].trim();
            }
            const match = /^\s*#\s*include\s*([<"])([^>"\r\n]+)[>"]/.exec(lines[line]);
            const diagnostic_line = depth === 0 ? line : root_line;
            if (!match) {
                if (/^\s*#\s*include\b/.test(lines[line])) {
                    edges.push({from: file, to: null, spelling: lines[line].trim(), line: line + 1, conditions: [...conditions], cycle: false});
                    issues.push({line: diagnostic_line, message: `Macro include in ${file} requires compiler preprocessing; navigation is unavailable.`});
                }
                continue;
            }
            const candidates = [...(match[1] === '"' ? [path.dirname(file)] : []), ...include_directories]
                .map(directory => path.resolve(directory, match[2]));
            let included: {file: string; text: string} | undefined;
            for (const candidate of [...new Set(candidates)]) {
                try { included = {file: candidate, text: await load_text(candidate)}; break; } catch { /* Explicit roots only. */ }
            }
            const edge: SourceIncludeEdge = {from: file, to: included?.file ?? null, spelling: match[2], line: line + 1,
                conditions: [...conditions], cycle: false};
            edges.push(edge);
            if (!included) {
                issues.push({line: diagnostic_line, message: `Include "${match[2]}" is unavailable; configure explicit include directories if needed.`});
                continue;
            }
            const included_key = keyOf(included.file);
            if (active.has(included_key)) {
                edge.cycle = true;
                issues.push({line: diagnostic_line, message: `Include cycle through ${included.file}; guards/conditional branches are not evaluated.`});
                continue;
            }
            if (visited.has(included_key)) continue;
            if (depth >= max_depth || visited.size >= max_files) {
                issues.push({line: diagnostic_line, message: `Include navigation limit reached (${max_files} files / ${max_depth} levels).`});
                continue;
            }
            await visit(included.file, included.text, depth + 1, diagnostic_line);
        }
        active.delete(key);
    };
    await visit(root_file, root_text, 0, 0);
    return {files, edges, issues, cancelled: token?.isCancellationRequested ?? false};
}
