import * as vscode from "vscode";
import { parseShaderDocument, ShaderMetaDocument } from "./parser";
import { ShaderMetaSchema } from "./schema";
import { BuildIncludeIndex } from "./include_index";
import * as fs from "node:fs/promises";

export class DocumentIndex {
    private readonly _documents = new Map<string, ShaderMetaDocument>();
    private readonly _timers = new Map<string, ReturnType<typeof setTimeout>>();
    private readonly _generations = new Map<string, number>();
    private _next_generation = 0;
    private readonly _source_documents = new Map<string, vscode.TextDocument>();
    private readonly _include_files = new Map<string, Set<string>>();

    public constructor(private readonly _schema: ShaderMetaSchema) {}

    public update(document: vscode.TextDocument): ShaderMetaDocument {
        const key = document.uri.toString();
        this._generations.set(key, ++this._next_generation);
        const parsed = parseShaderDocument(document, this._schema);
        this._documents.set(key, parsed);
        this._source_documents.set(key, document);
        return parsed;
    }

    public async UpdateIncludes(document: vscode.TextDocument,
        load_document = async (file: string): Promise<vscode.TextDocument> => {
            const opened = vscode.workspace.textDocuments.find(item => item.uri.fsPath.toLowerCase() === file.toLowerCase());
            if (opened) return opened;
            const lines = (await fs.readFile(file, "utf8")).split(/\r?\n/);
            // Reading an include must not open another root document and trigger recursive onDidOpen indexing.
            return {uri: vscode.Uri.file(file), lineCount: lines.length, lineAt: (line: number) => ({text: lines[line]})} as vscode.TextDocument;
        }, directories = vscode.workspace.getConfiguration("ailuShader", document.uri).get<string[]>("includeDirectories", [])):
        Promise<ShaderMetaDocument | undefined> {
        const key = document.uri.toString();
        const generation = this._generations.get(key);
        if (generation === undefined) return undefined;
        const generations = this._generations;
        const token = {get isCancellationRequested() { return generations.get(key) !== generation || document.isClosed; }} as vscode.CancellationToken;
        const result = await BuildIncludeIndex(document, this._schema, load_document, directories, token);
        if (this._generations.get(key) !== generation || document.isClosed)
            return undefined;
        this._documents.set(key, result.data);
        this._include_files.set(key, new Set(result.files.map(file => file.toLowerCase())));
        return result.data;
    }

    public GetDependents(document: vscode.TextDocument): vscode.TextDocument[] {
        return [...this._source_documents.entries()].filter(([key, source]) => key !== document.uri.toString() && !source.isClosed
            && this._include_files.get(key)?.has(document.uri.fsPath.toLowerCase())).map(([, source]) => source);
    }

    public scheduleUpdate(document: vscode.TextDocument, callback: (data: ShaderMetaDocument) => void): void {
        const key = document.uri.toString();
        const old_timer = this._timers.get(key);
        if (old_timer)
            clearTimeout(old_timer);
        this._timers.set(key, setTimeout(() => {
            this._timers.delete(key);
            callback(this.update(document));
        }, 150));
    }

    public get(document: vscode.TextDocument): ShaderMetaDocument {
        return this._documents.get(document.uri.toString()) ?? this.update(document);
    }

    public remove(document: vscode.TextDocument): void {
        const key = document.uri.toString();
        const timer = this._timers.get(key);
        if (timer)
            clearTimeout(timer);
        this._timers.delete(key);
        this._documents.delete(key);
        this._generations.delete(key);
        this._source_documents.delete(key);
        this._include_files.delete(key);
    }

    public dispose(): void {
        for (const timer of this._timers.values())
            clearTimeout(timer);
        this._timers.clear();
        this._generations.clear();
        this._documents.clear();
        this._source_documents.clear();
        this._include_files.clear();
    }
}
