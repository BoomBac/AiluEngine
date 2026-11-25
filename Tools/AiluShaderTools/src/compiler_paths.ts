import * as fs from "node:fs/promises";
import * as path from "node:path";

async function IsFile(file: string): Promise<boolean> {
    try { return (await fs.stat(file)).isFile(); } catch { return false; }
}

export async function ResolveDxcPath(configured: string, workspace_root?: string, search_path = process.env.PATH ?? ""): Promise<string> {
    const explicit = configured.trim();
    if (explicit) {
        if (!path.isAbsolute(explicit)) throw new Error("Set ailuShader.dxcPath to an absolute DXC executable path.");
        if (!await IsFile(explicit)) throw new Error(`DXC is missing or unreadable at ailuShader.dxcPath: ${explicit}`);
        return explicit;
    }
    const executable = process.platform === "win32" ? "dxc.exe" : "dxc";
    const candidates = workspace_root ? [path.join(workspace_root, "Tools/dxc/bin/x64", executable),
        path.join(workspace_root, "Engine/Ext/Packages/dxc/bin/x64", executable)] : [];
    for (const item of search_path.split(path.delimiter)) {
        const directory = item.trim().replace(/^"(.*)"$/, "$1");
        if (path.isAbsolute(directory)) candidates.push(path.join(directory, executable));
    }
    for (const candidate of candidates) if (await IsFile(candidate)) return candidate;
    throw new Error("DXC was not found in the workspace SDK or PATH. Set ailuShader.dxcPath to its absolute executable path.");
}
