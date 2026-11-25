export interface SourceMetadataField {
    key: string;
    value: string;
    line: number;
    key_start: number;
    key_end: number;
    value_start: number;
    value_end: number;
}

export function ParseMetadataField(line: string, line_number: number): SourceMetadataField | undefined {
    const keyword = /^(\s*\/\/\s*)multi_compile(?:\s+(.*))?$/i.exec(line);
    if (keyword) {
        const key_start = line.toLowerCase().indexOf("multi_compile");
        return {key: "multi_compile", value: keyword[2]?.trim() ?? "", line: line_number, key_start, key_end: key_start + 13,
            value_start: keyword[2] ? line.indexOf(keyword[2]) : line.length, value_end: line.length};
    }
    const match = /^(\s*\/\/\s*)([A-Za-z_][A-Za-z0-9_]*)(\s*):(.*)$/.exec(line);
    if (!match) return undefined;
    const key_start = match[1].length;
    const key_end = key_start + match[2].length;
    return {key: match[2], value: match[4].trim(), line: line_number, key_start, key_end,
        value_start: key_end + match[3].length + 1, value_end: line.length};
}

export function ExtractSourcePasses(text: string): {begin_line: number; end_line: number | null; fields: SourceMetadataField[]}[] {
    const passes: ReturnType<typeof ExtractSourcePasses> = [];
    let current: typeof passes[number] | undefined;
    for (const [line_number, line] of text.split(/\r?\n/).entries()) {
        if (line.trim().toLowerCase() === "//pass begin::") {
            if (current) passes.push(current);
            current = {begin_line: line_number, end_line: null, fields: []};
        } else if (line.trim().toLowerCase() === "//pass end::") {
            if (current) { current.end_line = line_number; passes.push(current); current = undefined; }
        } else if (current) {
            const field = ParseMetadataField(line, line_number);
            if (field) current.fields.push(field);
        }
    }
    if (current) passes.push(current);
    return passes;
}
