import * as vscode from "vscode";
import { ShaderMetaDocument } from "./parser";

export class ShaderDocumentSymbolProvider implements vscode.DocumentSymbolProvider {
    public constructor(private readonly _get_data: (document: vscode.TextDocument) => ShaderMetaDocument) {}

    public provideDocumentSymbols(document: vscode.TextDocument): vscode.DocumentSymbol[] {
        return this._get_data(document).passes.map((pass, index) => {
            const end_line = pass.end_line < 0 ? document.lineCount - 1 : pass.end_line;
            const range = new vscode.Range(pass.begin_line, 0, end_line, document.lineAt(end_line).text.length);
            const name = pass.fields.find(field => field.key.toLowerCase() === "name");
            const symbol = new vscode.DocumentSymbol(name?.value || `Pass ${index + 1}`, "Shader pass", vscode.SymbolKind.Module,
                range, name?.value_range ?? new vscode.Range(pass.begin_line, 0, pass.begin_line, document.lineAt(pass.begin_line).text.length));
            symbol.children = pass.fields.map(field => new vscode.DocumentSymbol(
                field.key.toLowerCase() === "multi_compile" ? `Keywords: ${field.value}` : `${field.key}: ${field.value}`,
                "Source metadata", field.key.toLowerCase() === "multi_compile" ? vscode.SymbolKind.Enum : vscode.SymbolKind.Property,
                new vscode.Range(field.key_range.start, field.value_range.end), field.key_range));
            return symbol;
        });
    }
}
