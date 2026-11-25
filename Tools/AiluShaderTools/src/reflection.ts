import { execFile } from "node:child_process";
import { promisify } from "node:util";
import * as fs from "node:fs/promises";
import { createHash } from "node:crypto";

export interface ReflectedResource {
    name: string;
    type: string;
    format: string;
    dimension: string;
    register: string;
    space: number;
    count: number | null;
    count_kind: "finite" | "unbounded";
    raw_count: string;
    raw_binding: string;
    evidence_line: number;
}

export interface ReflectedBuffer {
    name: string;
    size: number | null;
    evidence_line: number;
    members: {name: string; type: string; offset: number; size: number | null; evidence_line: number}[];
}

export interface ReflectionData {
    status: "available" | "unavailable" | "cancelled";
    reason: string | null;
    resources: ReflectedResource[];
    cbuffers: ReflectedBuffer[];
    dump_sha256: string;
    dump: string;
    source: {tool: string; arguments: string[]; bytecode_sha256: string | null};
}

export function ParseDxcDump(dump: string): Pick<ReflectionData, "status" | "reason" | "resources" | "cbuffers"> {
    const resources: ReflectedResource[] = [];
    const cbuffers: ReflectedBuffer[] = [];
    let buffer: ReflectedBuffer | undefined;
    let binding_section = false;
    const lines = dump.split(/\r?\n/);
    for (let index = 0; index < lines.length; ++index) {
        const line = lines[index];
        const begin = /^;\s*cbuffer\s+(\S+)\s*$/.exec(line);
        if (begin) { buffer = {name: begin[1], size: null, evidence_line: index + 1, members: []}; cbuffers.push(buffer); }
        if (buffer) {
            const end = /^;\s*}\s*(\S+);\s*;\s*Offset:\s*\d+\s+Size:\s*(\d+)/.exec(line);
            if (end?.[1] === buffer.name) { buffer.size = Number(end[2]); buffer = undefined; }
        }
        if (buffer) {
            const member = /^;\s+(.+?)\s+([A-Za-z_$]\w*(?:\[\d+\])?)\s*;\s*;\s*Offset:\s*(\d+)(?:\s+Size:\s*(\d+))?/.exec(line);
            if (member && !member[1].trim().startsWith("}")) buffer.members.push({name: member[2], type: member[1].trim(), offset: Number(member[3]),
                size: member[4] === undefined ? null : Number(member[4]), evidence_line: index + 1});
        }
        if (/^;\s*Resource Bindings:/.test(line)) binding_section = true;
        if (binding_section) {
            const row = /^;\s*(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+\S+\s+((?:cb|[tusb])\d+)(?:,space(\d+))?\s+(\d+|unbounded)\s*$/.exec(line);
            if (row) resources.push({name: row[1], type: row[2], format: row[3], dimension: row[4], register: row[5].replace(/^cb/, "b"),
                space: row[6] === undefined ? 0 : Number(row[6]), count: row[7] === "unbounded" ? null : Number(row[7]),
                count_kind: row[7] === "unbounded" ? "unbounded" : "finite", raw_count: row[7],
                raw_binding: `${row[5]}${row[6] === undefined ? "" : `,space${row[6]}`}`, evidence_line: index + 1});
            if (line && !line.startsWith(";")) binding_section = false;
        }
    }
    const known_format = /^;\s*Resource Bindings:/m.test(dump);
    return {status: known_format ? "available" : "unavailable", reason: known_format ? null : "DXC resource-bindings section unavailable or unrecognized.",
        resources, cbuffers};
}

export async function ReflectBytecode(dxc_path: string, bytecode: string, signal?: AbortSignal): Promise<ReflectionData> {
    let dump = "";
    let reason: string | null = null;
    let bytecode_sha256: string | null = null;
    let cancelled = signal?.aborted ?? false;
    try {
        bytecode_sha256 = createHash("sha256").update(await fs.readFile(bytecode)).digest("hex");
        dump = (await promisify(execFile)(dxc_path, ["-dumpbin", bytecode],
            {windowsHide: true, timeout: 30000, maxBuffer: 16 * 1024 * 1024, signal})).stdout;
    } catch (error) {
        cancelled = signal?.aborted ?? false;
        reason = String(error);
    }
    const parsed = ParseDxcDump(dump);
    return {...parsed, status: cancelled ? "cancelled" : reason ? "unavailable" : parsed.status, reason: reason ?? parsed.reason,
        dump, dump_sha256: createHash("sha256").update(dump).digest("hex"),
        source: {tool: dxc_path, arguments: ["-dumpbin", bytecode], bytecode_sha256}};
}
