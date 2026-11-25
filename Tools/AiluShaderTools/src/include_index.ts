import * as path from "node:path";
import * as vscode from "vscode";
import { parseShaderDocument, ShaderMetaDocument, ShaderStructuralError } from "./parser";
import { ShaderMetaSchema } from "./schema";

export interface ShaderIncludeResult {
    data: ShaderMetaDocument;
    files: string[];
    cancelled: boolean;
}

// Source navigation only: branches and include guards are deliberately not evaluated as a preprocessor.
export async function BuildIncludeIndex(root: vscode.TextDocument, schema: ShaderMetaSchema,
    load_document: (file: string) => Promise<vscode.TextDocument>, include_directories: string[] = [],
    token?: vscode.CancellationToken, max_files = 256, max_depth = 64): Promise<ShaderIncludeResult> {
    const data = parseShaderDocument(root, schema);
    const files: string[] = [];
    const visited = new Set<string>();
    const active = new Set<string>();
    const issues: ShaderStructuralError[] = [];
    const keyOf = (file: string): string => process.platform === "win32" ? path.resolve(file).toLowerCase() : path.resolve(file);
    const addIssue = (line: number, message: string): void => {
        issues.push({code: "AILU_SHADER_008", message, line, severity: vscode.DiagnosticSeverity.Information});
    };
    const visit = async (document: vscode.TextDocument, depth: number, root_line: number): Promise<void> => {
        if (token?.isCancellationRequested)
            return;
        const file = document.uri.fsPath;
        const key = keyOf(file);
        visited.add(key);
        active.add(key);
        files.push(file);
        if (document !== root) {
            const parsed = parseShaderDocument(document, schema);
            data.symbols.push(...parsed.symbols.map(symbol => ({...symbol, uri: document.uri})));
        }
        for (let line_number = 0; line_number < document.lineCount; ++line_number) {
            if (token?.isCancellationRequested)
                break;
            const text = document.lineAt(line_number).text;
            const match = /^\s*#\s*include\s*([<"])([^>"\r\n]+)[>"]/.exec(text);
            const diagnostic_line = document === root ? line_number : root_line;
            if (!match) {
                if (/^\s*#\s*include\b/.test(text))
                    addIssue(diagnostic_line, `Macro include in ${file} requires compiler preprocessing; navigation is unavailable.`);
                continue;
            }
            const candidates = [...(match[1] === '"' ? [path.dirname(file)] : []), ...include_directories]
                .map(directory => path.resolve(directory, match[2]));
            let included: vscode.TextDocument | undefined;
            for (const candidate of [...new Set(candidates)]) {
                try { included = await load_document(candidate); break; } catch { /* Try the next explicit include root. */ }
            }
            if (!included) {
                addIssue(diagnostic_line, `Include "${match[2]}" is unavailable; configure explicit include directories if needed.`);
                continue;
            }
            const included_key = keyOf(included.uri.fsPath);
            if (active.has(included_key)) {
                addIssue(diagnostic_line, `Include cycle through ${included.uri.fsPath}; guards/conditional branches are not evaluated.`);
                continue;
            }
            if (visited.has(included_key))
                continue;
            if (depth >= max_depth || visited.size >= max_files) {
                addIssue(diagnostic_line, `Include navigation limit reached (${max_files} files / ${max_depth} levels).`);
                continue;
            }
            await visit(included, depth + 1, diagnostic_line);
        }
        active.delete(key);
    };
    await visit(root, 0, 0);
    data.structural_errors.push(...issues);
    return {data, files, cancelled: token?.isCancellationRequested ?? false};
}
