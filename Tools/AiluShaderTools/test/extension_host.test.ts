import * as assert from "node:assert/strict";
import * as fs from "node:fs/promises";
import * as path from "node:path";
import { createHash } from "node:crypto";
import * as vscode from "vscode";

async function WaitUntil(condition: () => Promise<boolean> | boolean): Promise<void> {
    const deadline = Date.now() + 10000;
    while (Date.now() < deadline) {
        if (await condition()) return;
        await new Promise(resolve => setTimeout(resolve, 50));
    }
    throw new Error("Extension-host condition timed out.");
}

export async function run(): Promise<void> {
    const evidence = process.env.SHADER_TOOLS_VSCODE_EVIDENCE!;
    const default_output = process.env.SHADER_TOOLS_VSCODE_DEFAULT_OUTPUT === "1";
    const default_root = path.join(evidence, "user-data/User/globalStorage/ailu.ailu-shader-tools/outputs");
    const AssertDefaultOutput = (file: string): void => {
        if (default_output) assert.equal(path.resolve(file).toLowerCase().startsWith(default_root.toLowerCase() + path.sep), true, file);
    };
    const checks: string[] = [];
    let error_text: string | null = null;
    try {
        const extension = vscode.extensions.getExtension("ailu.ailu-shader-tools");
        assert.ok(extension, "installed target VSIX must be discoverable");
        assert.equal(path.resolve(extension.extensionPath).toLowerCase().startsWith(path.join(evidence, "extensions").toLowerCase() + path.sep), true,
            "target must load from the private installed extension directory, not extensionDevelopmentPath");
        await extension.activate();
        assert.equal(extension.isActive, true);
        const Hash = (data: Buffer): string => createHash("sha256").update(data).digest("hex");
        const expected_directory = path.dirname(process.env.SHADER_TOOLS_EXPECTED_EXTENSION_JS!);
        const modules = (await fs.readdir(expected_directory)).filter(file => file.endsWith(".js"));
        for (const file of modules) assert.equal(Hash(await fs.readFile(path.join(extension.extensionPath, "out/src", file))),
            Hash(await fs.readFile(path.join(expected_directory, file))), file);
        checks.push(`actual installed VSIX activated; all ${modules.length} packaged JS module hashes match expected build`);
        const grammar_file = "syntaxes/ailu-metadata.tmLanguage.json";
        assert.equal(Hash(await fs.readFile(path.join(extension.extensionPath, grammar_file))),
            Hash(await fs.readFile(path.resolve(expected_directory, "../..", grammar_file))));
        assert.equal(extension.packageJSON.contributes.grammars.some((entry: {injectTo: string[]}) => entry.injectTo.includes("source.hlsl")), true);
        checks.push("installed HLSL metadata injection grammar is registered and matches source asset hash");
        const commands = await vscode.commands.getCommands(true);
        for (const command of ["validateCurrentFile", "normalizeMetadata", "insertPass", "compilePass", "analyzeCurrentShader", "generateDocumentation", "cacheStatistics"])
            assert.equal(commands.includes(`ailuShader.${command}`), true, command);
        checks.push("all seven contributed commands registered");
        const uri = vscode.Uri.file(path.join(evidence, "workspace/smoke.hlsl"));
        let document = await vscode.workspace.openTextDocument(uri);
        await vscode.window.showTextDocument(document);
        if (default_output) {
            assert.equal(vscode.workspace.getConfiguration("ailuShader", uri).get<string>("compilerOutputDirectory", ""), "");
            assert.equal(vscode.workspace.getConfiguration("ailuShader", uri).get<string>("dxcPath", ""), "");
            const analysis = await vscode.commands.executeCommand<{json_file: string}>("ailuShader.analyzeCurrentShader");
            assert.ok(analysis, "Diagnostics must work without configuring an output directory");
            AssertDefaultOutput(analysis.json_file);
            await vscode.window.showTextDocument(document);
            checks.push("default diagnostics works with no output-directory setting and uses extension global storage");
        }
        await vscode.commands.executeCommand("ailuShader.validateCurrentFile");
        const symbols = await vscode.commands.executeCommand<vscode.DocumentSymbol[]>("vscode.executeDocumentSymbolProvider", uri);
        assert.equal(symbols?.length, 2);
        assert.equal(symbols[0].name, "Main");
        await WaitUntil(async () => {
            const locations = await vscode.commands.executeCommand<vscode.Location[]>("vscode.executeDefinitionProvider", uri, new vscode.Position(3, 12));
            return locations?.some(location => path.resolve(location.uri.fsPath).toLowerCase()
                === path.join(evidence, "workspace/entry.hlsli").toLowerCase()) ?? false;
        });
        checks.push("actual Pass outline and cross-include F12 provider");
        await vscode.commands.executeCommand("ailuShader.normalizeMetadata");
        await document.save();
        assert.equal(document.getText().includes("//info bein"), false);
        assert.equal(document.getText().includes("//Cull: Off"), true);
        checks.push("legacy alias normalization via real WorkspaceEdit and private file save");
        await vscode.workspace.getConfiguration("ailuShader", uri).update("lintSeverity", "off", vscode.ConfigurationTarget.Workspace);
        await WaitUntil(() => !vscode.languages.getDiagnostics(uri).some(item => item.code === "AILU_LINT_001"));
        await vscode.workspace.getConfiguration("ailuShader", uri).update("lintSeverity", "warning", vscode.ConfigurationTarget.Workspace);
        await WaitUntil(() => vscode.languages.getDiagnostics(uri).some(item => item.code === "AILU_LINT_001" && item.severity === vscode.DiagnosticSeverity.Warning));
        checks.push("lint configuration change refreshes actual diagnostic collection");
        const compiled = await vscode.commands.executeCommand<{status: string; bytecode: string; run_directory: string; response_file: string}>(
            "ailuShader.compilePass",
            {pass_index: 0, field_key: "vert", profile: "vs_6_6"});
        assert.equal(compiled?.status, "SUCCESS");
        AssertDefaultOutput(compiled!.run_directory);
        const compiled_dxc = JSON.parse(await fs.readFile(compiled!.response_file, "utf8")).dxc_path as string;
        if (default_output) assert.equal(path.resolve(compiled_dxc).toLowerCase()
            .startsWith(path.join(evidence, "workspace").toLowerCase() + path.sep), true, compiled_dxc);
        assert.equal((await fs.stat(compiled!.bytecode)).size > 0, true);
        checks.push("installed command selects parsed Pass and actually compiles with SDK DXC");
        await vscode.window.showTextDocument(document);
        const analysis = await vscode.commands.executeCommand<{json_file: string; html_file: string}>("ailuShader.analyzeCurrentShader");
        assert.ok(analysis);
        AssertDefaultOutput(analysis.json_file);
        const report = JSON.parse(await fs.readFile(analysis.json_file, "utf8"));
        assert.equal(report.reflection.status, "available");
        assert.equal(report.compiled_variants[0].status, "verified_explicit_compile");
        assert.equal((await fs.readFile(analysis.html_file, "utf8")).includes("--vscode-foreground"), true);
        checks.push("installed diagnostics command creates Webview and real JSON/HTML/reflection report");
        await vscode.window.showTextDocument(document);
        const docs = await vscode.commands.executeCommand<{markdown_file: string}>("ailuShader.generateDocumentation");
        assert.equal((await fs.readFile(docs!.markdown_file, "utf8")).includes("IncludedVS"), true);
        await vscode.window.showTextDocument(document);
        AssertDefaultOutput(docs!.markdown_file);
        const cache = await vscode.commands.executeCommand<{json_file: string}>("ailuShader.cacheStatistics", path.join(evidence, "cache"));
        AssertDefaultOutput(cache!.json_file);
        assert.equal(JSON.parse(await fs.readFile(cache!.json_file, "utf8")).logical_bytes, 4);
        checks.push("installed documentation and read-only cache-statistics commands");
        if (default_output) {
            const custom_root = path.join(evidence, "custom-output");
            await vscode.workspace.getConfiguration("ailuShader", uri).update("compilerOutputDirectory", custom_root, vscode.ConfigurationTarget.Workspace);
            await vscode.window.showTextDocument(document);
            const custom = await vscode.commands.executeCommand<{markdown_file: string}>("ailuShader.generateDocumentation");
            assert.ok(custom);
            assert.equal(path.resolve(custom.markdown_file).toLowerCase().startsWith(custom_root.toLowerCase() + path.sep), true);
            checks.push("explicit output setting overrides global storage in the installed extension");
        }
        await vscode.window.showTextDocument(document);
        let close_event = false;
        const close_subscription = vscode.workspace.onDidCloseTextDocument(closed => { if (closed.uri.toString() === uri.toString()) close_event = true; });
        // Observe the real SDK spawn (no fake process/result) so close cannot precede the command's lifetime subscription.
        const native_process = require("node:child_process");
        const original_spawn = native_process.spawn;
        const changed_document = new Promise<vscode.TextDocument>((resolve, reject) => {
            native_process.spawn = (...args: unknown[]) => {
                const child = original_spawn(...args);
                if (String(args[0]).toLowerCase() === compiled_dxc.toLowerCase()) {
                    child.once("spawn", () => {
                        native_process.spawn = original_spawn;
                        // The documented language-change API guarantees close/open events; closing an editor tab does not.
                        void vscode.languages.setTextDocumentLanguage(document, document.languageId === "json" ? "plaintext" : "json").then(resolve, reject);
                    });
                }
                return child;
            };
        });
        const closing_compile = vscode.commands.executeCommand("ailuShader.compilePass", {pass_index: 0, field_key: "vert", profile: "vs_6_6"});
        let reopened_document: vscode.TextDocument;
        try { reopened_document = await changed_document; await closing_compile; }
        finally { native_process.spawn = original_spawn; }
        await WaitUntil(() => close_event);
        close_subscription.dispose();
        document = reopened_document;
        await vscode.window.showTextDocument(document);
        const reopened = await vscode.commands.executeCommand<{json_file: string}>("ailuShader.analyzeCurrentShader");
        assert.equal(JSON.parse(await fs.readFile(reopened!.json_file, "utf8")).compiled_variants.length, 0,
            "closed roots must not regain a late compile result after reopening");
        checks.push("real document close/open event on language change cancels/discards pending compile and does not repopulate state");
        await vscode.window.showTextDocument(document);
        await WaitUntil(async () => (await vscode.commands.executeCommand<vscode.Location[]>("vscode.executeDefinitionProvider", uri, new vscode.Position(3, 12)))?.length > 0);
        const include_uri = vscode.Uri.file(path.join(evidence, "workspace/entry.hlsli"));
        const include = await vscode.workspace.openTextDocument(include_uri);
        const edit = new vscode.WorkspaceEdit();
        edit.replace(include_uri, new vscode.Range(0, 0, include.lineCount - 1, include.lineAt(include.lineCount - 1).text.length),
            "float4 RenamedVS(float4 p:POSITION):SV_Position{return p;}\n");
        await vscode.workspace.applyEdit(edit);
        await WaitUntil(async () => !(await vscode.commands.executeCommand<vscode.Location[]>("vscode.executeDefinitionProvider", uri, new vscode.Position(3, 12)))?.length);
        checks.push("real include edit invalidates open parent symbols without a workspace scan");
        await include.save();
    } catch (error) { error_text = error instanceof Error ? error.stack ?? error.message : String(error); throw error; }
    finally {
        await fs.writeFile(path.join(evidence, "extension-host-result.json"), JSON.stringify({schema: 1, status: error_text ? "FAIL" : "PASS", checks,
            error: error_text, vscode_version: vscode.version, native_keyboard_mouse: "NOT_RUN", native_visual_acceptance: "NOT_RUN", gpu_preview: "NOT_IMPLEMENTED"}, null, 2));
    }
}
