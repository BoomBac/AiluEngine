import * as vscode from "vscode";
import { ResolveOutputDirectory } from "./output_paths";
import { ResolveDxcPath } from "./compiler_paths";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { DocumentIndex } from "./document_index";
import { CompileResult } from "./dxc_runner";
import { Analyze } from "./analysis_report";
import { GenerateDocumentation, WriteCacheStatistics } from "./workflow_tools";

export function RegisterWorkflowCommands(context: vscode.ExtensionContext, index: DocumentIndex,
    last_compile: (uri: vscode.Uri) => CompileResult | undefined): void {
    const output = vscode.window.createOutputChannel("Ailu Shader Diagnostics");
    const controllers = new Set<AbortController>();
    let disposed = false;
    context.subscriptions.push(output, {dispose: () => { disposed = true; for (const controller of controllers) controller.abort(); controllers.clear(); }},
        vscode.commands.registerCommand("ailuShader.analyzeCurrentShader", async () => {
            const document = vscode.window.activeTextEditor?.document;
            if (!document || disposed) return;
            if (document.isDirty) { void vscode.window.showWarningMessage("Save the shader before analyzing disk source."); return; }
            const settings = vscode.workspace.getConfiguration("ailuShader", document.uri);
            const compiled = last_compile(document.uri);
            const passes = index.get(document).passes.map((pass, pass_index) => ({name: pass.fields.find(field => field.key.toLowerCase() === "name")?.value
                ?? `Pass ${pass_index + 1}`, groups: pass.fields.filter(field => field.key.toLowerCase() === "multi_compile")
                    .map(field => field.value.split(/\s+/).filter(Boolean))}));
            try {
                const dxc_path = compiled?.bytecode ? await ResolveDxcPath(settings.get<string>("dxcPath", ""),
                    vscode.workspace.getWorkspaceFolder(document.uri)?.uri.fsPath) : undefined;
                const result = await vscode.window.withProgress({location: vscode.ProgressLocation.Notification, title: "Analyzing shader", cancellable: true},
                    async (_progress, token) => {
                        const controller = new AbortController();
                        controllers.add(controller);
                        const subscription = token.onCancellationRequested(() => controller.abort());
                        try {
                            return await Analyze({schema: 1, source_file: document.uri.fsPath,
                                output_root: ResolveOutputDirectory(settings.get<string>("compilerOutputDirectory", ""), context.globalStorageUri.fsPath),
                                include_directories: settings.get<string[]>("includeDirectories", []), passes, variant_budget: settings.get<number>("variantBudget", 256),
                                compiled_results: compiled ? [path.join(compiled.run_directory, "result.json")] : [],
                                ...(compiled?.bytecode ? {dxc_path, bytecode_file: compiled.bytecode} : {})}, controller.signal);
                        } finally { subscription.dispose(); controllers.delete(controller); }
                    });
                if (disposed || document.isClosed) return {json_file: result.json_file, html_file: result.html_file};
                const panel = vscode.window.createWebviewPanel("ailuShaderDiagnostics", "Ailu Shader Diagnostics", vscode.ViewColumn.Beside,
                    {enableScripts: false, localResourceRoots: []});
                panel.webview.html = await fs.readFile(result.html_file, "utf8");
                context.subscriptions.push(panel);
                output.appendLine(`JSON: ${result.json_file}\nHTML: ${result.html_file}`);
                return {json_file: result.json_file, html_file: result.html_file};
            } catch (error) { if (!disposed) { output.appendLine(String(error)); output.show(true); } }
        }),
        vscode.commands.registerCommand("ailuShader.generateDocumentation", async () => {
            const document = vscode.window.activeTextEditor?.document;
            if (!document || disposed) return;
            if (document.isDirty) { void vscode.window.showWarningMessage("Save the shader before documenting disk source."); return; }
            try {
                const result = await GenerateDocumentation(document.uri.fsPath,
                    ResolveOutputDirectory(vscode.workspace.getConfiguration("ailuShader", document.uri)
                        .get<string>("compilerOutputDirectory", ""), context.globalStorageUri.fsPath));
                if (!disposed && !document.isClosed) await vscode.window.showTextDocument(vscode.Uri.file(result.markdown_file), {preview: false});
                return result;
            } catch (error) { if (!disposed) { output.appendLine(String(error)); output.show(true); } }
        }),
        vscode.commands.registerCommand("ailuShader.cacheStatistics", async (explicit_directory?: string) => {
            if (disposed) return;
            const document = vscode.window.activeTextEditor?.document;
            const settings = vscode.workspace.getConfiguration("ailuShader", document?.uri);
            const selected = explicit_directory || settings.get<string>("shaderCacheDirectory", "")
                || (await vscode.window.showOpenDialog({canSelectFolders: true, canSelectFiles: false, canSelectMany: false,
                    title: "Choose a shader cache directory (read only)"}))?.[0]?.fsPath;
            if (!selected) return;
            try {
                const json_file = await vscode.window.withProgress({location: vscode.ProgressLocation.Notification, title: "Reading shader cache metadata", cancellable: true},
                    async (_progress, token) => {
                        const controller = new AbortController(); controllers.add(controller);
                        const subscription = token.onCancellationRequested(() => controller.abort());
                        if (token.isCancellationRequested || disposed) controller.abort();
                        try {
                            return await WriteCacheStatistics(selected,
                                ResolveOutputDirectory(settings.get<string>("compilerOutputDirectory", ""), context.globalStorageUri.fsPath),
                                100000, controller.signal);
                        }
                        finally { subscription.dispose(); controllers.delete(controller); }
                    });
                if (!disposed) await vscode.window.showTextDocument(vscode.Uri.file(json_file), {preview: false});
                return {json_file};
            } catch (error) { if (!disposed) { output.appendLine(String(error)); output.show(true); } }
        }));
}
