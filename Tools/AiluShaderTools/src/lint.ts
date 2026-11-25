import * as vscode from "vscode";
import type { ShaderMetaDocument } from "./parser";

export type LintLevel = "off" | "hint" | "information" | "warning";

export function ProvideConservativeLint(data: ShaderMetaDocument, level: LintLevel): vscode.Diagnostic[] {
    if (level === "off") return [];
    const severity = level === "warning" ? vscode.DiagnosticSeverity.Warning : level === "information"
        ? vscode.DiagnosticSeverity.Information : vscode.DiagnosticSeverity.Hint;
    const result: vscode.Diagnostic[] = [];
    const names = new Set<string>();
    const add = (code: string, message: string, range: vscode.Range): void => {
        const diagnostic = new vscode.Diagnostic(range, message, severity);
        diagnostic.code = code; diagnostic.source = "Ailu conservative lint"; result.push(diagnostic);
    };
    for (const pass of data.passes) {
        const name = pass.fields.find(field => field.key.toLowerCase() === "name");
        if (name?.value) {
            if (names.has(name.value)) add("AILU_LINT_001", `Repeated pass name "${name.value}"; verify the intended named lookup.`, name.value_range);
            names.add(name.value);
        }
        const keywords = new Set<string>();
        for (const field of pass.fields.filter(field => field.key.toLowerCase() === "multi_compile")) {
            const group = new Set(field.value.split(/\s+/).filter(keyword => keyword && keyword !== "_"));
            for (const keyword of group) {
                if (keywords.has(keyword)) add("AILU_LINT_002", `Keyword "${keyword}" occurs in multiple source groups; runtime interpretation is not inferred.`, field.value_range);
                keywords.add(keyword);
            }
        }
    }
    return result;
}
