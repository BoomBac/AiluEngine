import * as vscode from "vscode";
import { parseShaderDocument, ShaderMetaDocument } from "./parser";
import { ShaderMetaSchema } from "./schema";
import { BuildIncludeIndex } from "./include_index";

export class DocumentIndex {
    private readonly _documents = new Map<string, ShaderMetaDocument>();
    private readonly _timers = new Map<string, ReturnType<typeof setTimeout>>();
    private readonly _generations = new Map<string, number>();
    private _next_generation = 0;

    public constructor(private readonly _schema: ShaderMetaSchema) {}

    public update(document: vscode.TextDocument): ShaderMetaDocument {
        const key = document.uri.toString();
        this._generations.set(key, ++this._next_generation);
        const parsed = parseShaderDocument(document, this._schema);
        this._documents.set(key, parsed);
        return parsed;
    }

    public async UpdateIncludes(document: vscode.TextDocument): Promise<ShaderMetaDocument | undefined> {
        const key = document.uri.toString();
        const generation = this._generations.get(key);
        const directories = vscode.workspace.getConfiguration("ailuShader", document.uri).get<string[]>("includeDirectories", []);
        const result = await BuildIncludeIndex(document, this._schema,
            file => Promise.resolve(vscode.workspace.openTextDocument(vscode.Uri.file(file))), directories);
        if (this._generations.get(key) !== generation || document.isClosed)
            return undefined;
        this._documents.set(key, result.data);
        return result.data;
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
    }

    public dispose(): void {
        for (const timer of this._timers.values())
            clearTimeout(timer);
        this._timers.clear();
        this._generations.clear();
        this._documents.clear();
    }
}
