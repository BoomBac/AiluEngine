import * as assert from "node:assert/strict";
import * as path from "node:path";
import * as vscode from "vscode";
import { BuildIncludeIndex } from "../src/include_index";
import { loadSchema } from "../src/schema";
import { ShaderDefinitionProvider } from "../src/definition_provider";
import { ShaderDocumentSymbolProvider } from "../src/document_symbol_provider";
import { provideDiagnostics } from "../src/diagnostic_provider";
import { DocumentIndex } from "../src/document_index";

function Document(file: string, text: string): vscode.TextDocument {
    const lines = text.split(/\r?\n/);
    return {uri: {fsPath: path.resolve(file), toString: () => file}, lineCount: lines.length,
        lineAt: (line: number) => ({text: lines[line]})} as unknown as vscode.TextDocument;
}

export async function RunIncludeTests(): Promise<void> {
    const schema = loadSchema(path.resolve(__dirname, "../.."));
    const root = Document("fixtures/根/main.hlsl", ["//info begin", "//pass begin::", "//name: 主通道", "//vert: IncludedVS",
        "//multi_compile _ FOG", "//Cull: none", "//ZTest: Never", "//pass end::", "//info end",
        '#if FEATURE_UNKNOWN', '#include "../共享/entry.hlsli"', "#endif", '#include "../共享/entry.hlsli"', "#include MACRO_HEADER"].join("\r\n"));
    const include = Document("fixtures/共享/entry.hlsli", 'float4 IncludedVS(float4 p : POSITION) : SV_Position { return p; }\r\n#include "../根/main.hlsl"');
    const documents = new Map([root, include].map(document => [document.uri.fsPath, document]));
    const loaded: string[] = [];
    const loader = async (file: string): Promise<vscode.TextDocument> => {
        loaded.push(file);
        const found = documents.get(file);
        if (!found) throw new Error("missing");
        return found;
    };
    const result = await BuildIncludeIndex(root, schema, loader);
    assert.equal(result.files.length, 2, "deduplicate repeated includes");
    assert.equal(result.data.symbols.find(symbol => symbol.name === "IncludedVS")?.range.start.character, 7);
    const definitions = new ShaderDefinitionProvider(schema, () => result.data)
        .provideDefinition(root, new vscode.Position(3, 12));
    assert.equal(definitions.length, 1);
    assert.equal(definitions[0].uri.fsPath, include.uri.fsPath);
    const outline = new ShaderDocumentSymbolProvider(() => result.data).provideDocumentSymbols(root);
    assert.equal(outline[0].name, "主通道");
    assert.equal(outline[0].children.some(child => child.name === "Keywords: _ FOG"), true);
    const diagnostics = provideDiagnostics(root, schema, result.data);
    assert.equal(diagnostics.filter(item => item.severity === vscode.DiagnosticSeverity.Error).length, 0);
    assert.equal(diagnostics.some(item => item.message.includes("Include cycle")), true);
    assert.equal(diagnostics.some(item => item.message.includes("Macro include")), true);
    const limited = await BuildIncludeIndex(root, schema, loader, [], undefined, 1);
    assert.equal(limited.files.length, 1);
    assert.equal(limited.data.structural_errors.some(issue => issue.message.includes("limit reached")), true);
    const cancelled = await BuildIncludeIndex(root, schema, loader, [], {isCancellationRequested: true} as vscode.CancellationToken);
    assert.equal(cancelled.cancelled, true);
    assert.equal(cancelled.files.length, 0);
    const missing = await BuildIncludeIndex(Document("fixtures/missing.hlsl", '#include "absent.hlsli"'), schema, loader);
    assert.equal(missing.data.structural_errors.some(issue => issue.message.includes("unavailable")), true);
    const invalid = Document("fixtures/invalid.hlsl", "//info begin\n//pass begin::\n//Bogus: value\n//pass end::\n//info end");
    assert.equal(provideDiagnostics(invalid, schema).some(item => item.code === "AILU_SHADER_001"), true);
    assert.equal(loaded.length > 0, true);
    const index = new DocumentIndex(schema);
    index.update(root);
    await index.UpdateIncludes(root, loader, []);
    assert.deepEqual(index.GetDependents(include), [root]);
    const changed = Document("fixtures/共享/entry.hlsli", "float4 RenamedVS() : SV_Position { return 0; }");
    documents.set(changed.uri.fsPath, changed);
    index.update(root);
    await index.UpdateIncludes(root, loader, []);
    assert.equal(index.get(root).symbols.some(symbol => symbol.name === "IncludedVS"), false);
    assert.equal(index.get(root).symbols.some(symbol => symbol.name === "RenamedVS"), true);
    let finish!: (document: vscode.TextDocument) => void;
    let loader_started!: () => void;
    const wait_for_loader = new Promise<void>(resolve => { loader_started = resolve; });
    index.update(root);
    let delay_first = true;
    const pending = index.UpdateIncludes(root, () => {
        if (!delay_first) return Promise.resolve(changed);
        delay_first = false;
        return new Promise(resolve => { finish = resolve; loader_started(); });
    }, []);
    await wait_for_loader;
    index.remove(root);
    finish(changed);
    assert.equal(await pending, undefined, "closing a root discards pending include results");
    index.dispose();
    for (const [value, valid] of [["Src,OneMinusSrc", true], ["Src,OneMinusSrc,One,OneMinusSrc", true],
        ["Src,OneMinusSrc,One", false], ["Src,,One,Zero", false], ["Invalid,One", false]] as const) {
        const blend = Document("fixtures/blend.hlsl", `//info begin\n//pass begin::\n//Blend: ${value}\n//pass end::\n//info end`);
        assert.equal(provideDiagnostics(blend, schema).some(item => item.code === "AILU_SHADER_002"), !valid);
    }
    console.log("Include index tests passed (CRLF, Unicode, conditional/cycle/macro/missing include, limits, cancellation, outline, navigation, aliases).");
}
