import * as fs from "node:fs/promises";
import * as path from "node:path";
import { randomUUID } from "node:crypto";

export function ResolveOutputDirectory(configured: string, storage_root: string): string {
    const output_root = configured.trim() || path.join(storage_root, "outputs");
    if (!path.isAbsolute(output_root)) throw new Error("Output directory must be an absolute path.");
    return output_root;
}

export async function CreateEvidenceRun(output_root: string, prefix: string): Promise<string> {
    if (!path.isAbsolute(output_root)) throw new Error("Output directory must be an explicit absolute path.");
    await fs.mkdir(output_root, {recursive: true});
    const physical = await fs.realpath(output_root);
    const run_directory = path.join(physical, `${prefix}-${randomUUID()}`);
    await fs.mkdir(run_directory);
    return run_directory;
}
