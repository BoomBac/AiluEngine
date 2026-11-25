import * as fs from "node:fs/promises";
import { GenerateDocumentation, WriteCacheStatistics } from "./workflow_tools";

async function Main(): Promise<void> {
    const [mode, input] = process.argv.slice(2);
    if (!["docs", "cache"].includes(mode) || !input) throw new Error("Usage: node out/src/workflow_cli.js <docs|cache> @<request.json>");
    const request = JSON.parse(await fs.readFile(input.replace(/^@/, ""), "utf8"));
    if (request?.schema !== 1 || typeof request.output_root !== "string") throw new Error("Workflow request requires schema=1 and string output_root.");
    if (mode === "docs") {
        if (typeof request.source_file !== "string") throw new Error("Documentation request requires source_file.");
        console.log(JSON.stringify(await GenerateDocumentation(request.source_file, request.output_root)));
    } else {
        if (typeof request.cache_directory !== "string") throw new Error("Cache request requires cache_directory.");
        const json_file = await WriteCacheStatistics(request.cache_directory, request.output_root, request.max_files ?? 100000);
        const report = JSON.parse(await fs.readFile(json_file, "utf8"));
        console.log(JSON.stringify({json_file, status: report.status}));
        process.exitCode = report.status === "available" ? 0 : report.status === "cancelled" ? 130 : 1;
    }
}
if (require.main === module) void Main().catch(error => { console.error(String(error)); process.exitCode = 2; });
