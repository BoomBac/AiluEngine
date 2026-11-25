import * as vscode from "vscode";
import { Compile } from "./dxc_runner";
import { DocumentIndex } from "./document_index";
import { findField, ShaderMetaSchema } from "./schema";

export function RegisterCompileCommand(context: vscode.ExtensionContext, index: DocumentIndex, schema: ShaderMetaSchema): void {
    const output = vscode.window.createOutputChannel("Ailu Shader Compiler");
    const diagnostics = vscode.languages.createDiagnosticCollection("ailu-dxc");
    context.subscriptions.push(output, diagnostics, vscode.commands.registerCommand("ailuShader.compilePass", async () => {
        const document = vscode.window.activeTextEditor?.document;
        if (!document) return;
        if (document.isDirty) { void vscode.window.showWarningMessage("Save the shader before compiling its disk source."); return; }
        const settings = vscode.workspace.getConfiguration("ailuShader", document.uri);
        const options = index.get(document).passes.flatMap((pass, pass_index) => {
            const pass_name = pass.fields.find(field => field.key.toLowerCase() === "name")?.value ?? `Pass ${pass_index + 1}`;
            return pass.fields.filter(field => findField(schema, field.key)?.[1].type === "shader_entry")
                .map(field => ({label: `${pass_name} / ${field.key}: ${field.value}`, entry: field.value,
                    stage: findField(schema, field.key)?.[1].stage ?? ""}));
        });
        const selected = await vscode.window.showQuickPick(options, {placeHolder: "Choose a parsed Pass entry (explicit source compile only)"});
        if (!selected) return;
        const profiles = settings.get<Record<string, string>>("compileProfiles", {});
        const profile = profiles[selected.stage] || await vscode.window.showInputBox({prompt: "Explicit DXC profile, e.g. vs_6_6 (no runtime defaults inferred)"});
        if (!profile) return;
        diagnostics.clear();
        try {
            const result = await vscode.window.withProgress({location: vscode.ProgressLocation.Notification, title: "Compiling Ailu shader", cancellable: true},
                async (_progress, token) => {
                    const controller = new AbortController();
                    const subscription = token.onCancellationRequested(() => controller.abort());
                    try {
                        return await Compile({dxc_path: settings.get<string>("dxcPath", ""), source_file: document.uri.fsPath,
                            output_root: settings.get<string>("compilerOutputDirectory", ""), entry: selected.entry, profile,
                            defines: settings.get<string[]>("compileDefines", []), include_directories: settings.get<string[]>("includeDirectories", []),
                            timeout_ms: settings.get<number>("compileTimeoutMs", 30000), language_version: settings.get<string>("hlslVersion") || undefined},
                            controller.signal);
                    } finally { subscription.dispose(); }
                });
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
        } catch (error) { output.appendLine(String(error)); output.show(true); }
    }));
}
