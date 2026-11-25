import * as vscode from "vscode";
import { parseShaderDocument, ShaderMetaDocument } from "./parser";
import { ShaderMetaSchema } from "./schema";
import { ScanSourceGraph, SourceIncludeEdge } from "./source_graph";

export interface ShaderIncludeResult {
    data: ShaderMetaDocument;
    files: string[];
    edges: SourceIncludeEdge[];
    cancelled: boolean;
}

// Source navigation only: branches and include guards are deliberately not evaluated as a preprocessor.
export async function BuildIncludeIndex(root: vscode.TextDocument, schema: ShaderMetaSchema,
    load_document: (file: string) => Promise<vscode.TextDocument>, include_directories: string[] = [],
    token?: vscode.CancellationToken, max_files = 256, max_depth = 64): Promise<ShaderIncludeResult> {
    const textOf = (document: vscode.TextDocument): string => Array.from({length: document.lineCount}, (_, line) => document.lineAt(line).text).join("\n");
    const documents = new Map([[root.uri.fsPath, root]]);
    const graph = await ScanSourceGraph(root.uri.fsPath, textOf(root), include_directories, async file => {
        const document = await load_document(file);
        documents.set(file, document);
        return textOf(document);
    }, token, max_files, max_depth);
    const data = parseShaderDocument(root, schema);
    for (const source of graph.files.slice(1)) {
        const document = documents.get(source.file)!;
        data.symbols.push(...parseShaderDocument(document, schema).symbols.map(symbol => ({...symbol, uri: document.uri})));
    }
    data.structural_errors.push(...graph.issues.map(issue => ({...issue, code: "AILU_SHADER_008", severity: vscode.DiagnosticSeverity.Information})));
    return {data, files: graph.files.map(file => file.file), edges: graph.edges, cancelled: graph.cancelled};
}
