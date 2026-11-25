import * as vscode from "vscode";
import { ResolveOutputDirectory } from "./output_paths";
import { ResolveDxcPath } from "./compiler_paths";
import { Compile, CompileResult } from "./dxc_runner";
import { DocumentIndex } from "./document_index";
import { findField, ShaderMetaSchema } from "./schema";

export function RegisterCompileCommand(context: vscode.ExtensionContext, index: DocumentIndex, schema: ShaderMetaSchema): (uri: vscode.Uri) => CompileResult | undefined {
    const output = vscode.window.createOutputChannel("Ailu Shader Compiler");
    const diagnostics = vscode.languages.createDiagnosticCollection("ailu-dxc");
    const results = new Map<string, CompileResult>();
    const controllers = new Set<AbortController>();
    let disposed = false;
    context.subscriptions.push(output, diagnostics, {dispose: () => {
        disposed = true; for (const controller of controllers) controller.abort(); controllers.clear(); results.clear();
    }},
        vscode.workspace.onDidCloseTextDocument(document => results.delete(document.uri.toString())),
        vscode.commands.registerCommand("ailuShader.compilePass", async (selection?: {pass_index: number; field_key: string; profile?: string}) => {
        const document = vscode.window.activeTextEditor?.document;
        if (!document || disposed) return;
        if (document.isDirty) { void vscode.window.showWarningMessage("Save the shader before compiling its disk source."); return; }
        const settings = vscode.workspace.getConfiguration("ailuShader", document.uri);
        const options = index.get(document).passes.flatMap((pass, pass_index) => {
            const pass_name = pass.fields.find(field => field.key.toLowerCase() === "name")?.value ?? `Pass ${pass_index + 1}`;
            return pass.fields.filter(field => findField(schema, field.key)?.[1].type === "shader_entry")
                .map(field => ({label: `${pass_name} / ${field.key}: ${field.value}`, entry: field.value,
                    stage: findField(schema, field.key)?.[1].stage ?? "", pass_index, field_key: field.key}));
        });
        const selected = selection ? options.find(item => item.pass_index === selection.pass_index && item.field_key.toLowerCase() === selection.field_key.toLowerCase())
            : await vscode.window.showQuickPick(options, {placeHolder: "Choose a parsed Pass entry (explicit source compile only)"});
        if (!selected) return;
        const profiles = settings.get<Record<string, string>>("compileProfiles", {});
        const profile = selection?.profile || profiles[selected.stage] || await vscode.window.showInputBox({prompt: "Explicit DXC profile, e.g. vs_6_6 (no runtime defaults inferred)"});
        if (!profile) return;
        diagnostics.clear();
        try {
            const dxc_path = await ResolveDxcPath(settings.get<string>("dxcPath", ""),
                vscode.workspace.getWorkspaceFolder(document.uri)?.uri.fsPath);
            let document_closed = false;
            const result = await vscode.window.withProgress({location: vscode.ProgressLocation.Notification, title: "Compiling Ailu shader", cancellable: true},
                async (_progress, token) => {
                    const controller = new AbortController();
                    controllers.add(controller);
                    const subscription = token.onCancellationRequested(() => controller.abort());
                    const close_subscription = vscode.workspace.onDidCloseTextDocument(closed => {
                        if (closed.uri.toString() === document.uri.toString()) { document_closed = true; controller.abort(); }
                    });
                    if (token.isCancellationRequested || document.isClosed) controller.abort();
                    try {
                        return await Compile({dxc_path, source_file: document.uri.fsPath,
                            output_root: ResolveOutputDirectory(settings.get<string>("compilerOutputDirectory", ""), context.globalStorageUri.fsPath),
                            entry: selected.entry, profile,
                            defines: settings.get<string[]>("compileDefines", []), include_directories: settings.get<string[]>("includeDirectories", []),
                            timeout_ms: settings.get<number>("compileTimeoutMs", 30000), language_version: settings.get<string>("hlslVersion") || undefined},
                            controller.signal);
                    } finally { subscription.dispose(); close_subscription.dispose(); controllers.delete(controller); }
                });
            if (document_closed || document.isClosed || disposed) return result;
            output.appendLine(`${result.command}\n${result.stdout}\n${result.stderr}\n${result.diagnostic_text}\n${result.status}: ${result.bytecode ?? "no successful artifact"}`);
            output.appendLine("Source compile uses explicit settings only; runtime variant equivalence is unsupported.");
            const by_file = new Map<string, vscode.Diagnostic[]>();
            for (const item of result.diagnostics) {
                const range = new vscode.Range(Math.max(0, item.line - 1), Math.max(0, item.column - 1),
                    Math.max(0, item.line - 1), Math.max(0, item.column));
                const diagnostic = new vscode.Diagnostic(range, item.message, item.severity === "error" ? vscode.DiagnosticSeverity.Error
                    : item.severity === "warning" ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Information);
                diagnostic.source = "DXC (explicit source compile)";
                by_file.set(item.file, [...(by_file.get(item.file) ?? []), diagnostic]);
            }
            for (const [file, items] of by_file) diagnostics.set(vscode.Uri.file(file), items);
            output.show(true);
            results.set(document.uri.toString(), result);
            return result;
        } catch (error) { if (!disposed) { output.appendLine(String(error)); output.show(true); } }
    }));
    return uri => results.get(uri.toString());
}
