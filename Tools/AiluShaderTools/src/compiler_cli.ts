import * as fs from "node:fs/promises";
import { Compile, CompileRequest } from "./dxc_runner";

export function DecodeRequest(value: unknown): CompileRequest {
    if (!value || typeof value !== "object") throw new Error("Compile response must be an object with schema=1.");
    const request = value as Record<string, unknown>;
    if (request.schema !== 1) throw new Error("Unsupported or missing compile response schema; expected 1.");
    for (const key of ["dxc_path", "source_file", "output_root", "entry", "profile"])
        if (typeof request[key] !== "string" || !request[key]) throw new Error(`Compile response requires string ${key}.`);
    for (const key of ["defines", "include_directories"])
        if (!Array.isArray(request[key]) || request[key].some((item: unknown) => typeof item !== "string"))
            throw new Error(`Compile response requires string array ${key}.`);
    if (typeof request.timeout_ms !== "number") throw new Error("Compile response requires numeric timeout_ms.");
    if (request.language_version !== undefined && typeof request.language_version !== "string")
        throw new Error("Compile response language_version must be a string when present.");
    return request as unknown as CompileRequest;
}

async function Main(): Promise<void> {
    const [, , request_file] = process.argv;
    if (!request_file) throw new Error("Usage: node out/src/compiler_cli.js @<explicit-request.json>");
    const controller = new AbortController();
    const cancel = (): void => controller.abort();
    process.once("SIGINT", cancel);
    try {
        const request = DecodeRequest(JSON.parse(await fs.readFile(request_file.replace(/^@/, ""), "utf8")));
        const result = await Compile(request, controller.signal);
        console.log(JSON.stringify(result, null, 2));
        process.exitCode = result.status === "SUCCESS" ? 0 : result.status === "CANCELLED" ? 130 : 1;
    } finally { process.removeListener("SIGINT", cancel); }
}
if (require.main === module) void Main().catch(error => { console.error(String(error)); process.exitCode = 2; });
