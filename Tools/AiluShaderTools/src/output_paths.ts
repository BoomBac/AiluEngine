import * as fs from "node:fs/promises";
import * as path from "node:path";
import { randomUUID } from "node:crypto";

export async function CreateEvidenceRun(output_root: string, prefix: string): Promise<string> {
    const root = path.resolve("F:/AiluEngine/TestArtifacts");
    if (!path.isAbsolute(output_root) || !path.resolve(output_root).toLowerCase().startsWith(root.toLowerCase() + path.sep))
        throw new Error("Output must be an explicit task directory in F:/AiluEngine/TestArtifacts.");
    await fs.mkdir(output_root, {recursive: true});
    const physical = await fs.realpath(output_root);
    if (!physical.toLowerCase().startsWith((await fs.realpath(root)).toLowerCase() + path.sep)) throw new Error("Output resolves outside TestArtifacts.");
    const run_directory = path.join(physical, `${prefix}-${randomUUID()}`);
    await fs.mkdir(run_directory);
    return run_directory;
}
