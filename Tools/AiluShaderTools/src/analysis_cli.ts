import * as fs from "node:fs/promises";
import { Analyze, DecodeAnalysisRequest } from "./analysis_report";

async function Main(): Promise<void> {
    const input = process.argv[2];
    if (!input) throw new Error("Usage: node out/src/analysis_cli.js @<analysis-request.json>");
    const controller = new AbortController();
    const cancel = (): void => controller.abort();
    process.once("SIGINT", cancel);
    try {
        const result = await Analyze(DecodeAnalysisRequest(JSON.parse(await fs.readFile(input.replace(/^@/, ""), "utf8"))), controller.signal);
        console.log(JSON.stringify({json_file: result.json_file, html_file: result.html_file}));
        process.exitCode = controller.signal.aborted ? 130 : 0;
    } finally { process.removeListener("SIGINT", cancel); }
}
if (require.main === module) void Main().catch(error => { console.error(String(error)); process.exitCode = 2; });
