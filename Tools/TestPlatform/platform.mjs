import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const kCategories = ['CPU', 'GPU', 'Editor', 'Player', 'Benchmark'];
export const kVariables = ['worktree', 'binaries', 'build', 'project', 'output', 'fixture', 'editor', 'mcp', 'python'];
export const kDefaultManifest = fileURLToPath(new URL('./cases.json', import.meta.url));

export function Expand(value, variables) {
    return value.replace(/\$\{([^}]+)\}/g, (_, key) => {
        if (!kVariables.includes(key)) throw new Error(`Unknown placeholder: ${key}`);
        if (!variables[key]) throw new Error(`Unresolved placeholder: ${key}`);
        return variables[key];
    });
}

export function LoadManifest(file, worktree) {
    const manifest = JSON.parse(fs.readFileSync(file, 'utf8'));
    if (manifest.schema_version !== 1 || !Array.isArray(manifest.cases)) throw new Error('Unsupported manifest schema');
    const ids = new Set();
    for (const entry of manifest.cases) {
        if (!/^[a-z0-9][a-z0-9_.-]*$/.test(entry.id) || ids.has(entry.id)) throw new Error(`Invalid/duplicate case id: ${entry.id}`);
        ids.add(entry.id);
        if (!kCategories.includes(entry.category) || !['Cpu', 'Gpu', 'Desktop'].includes(entry.resource)) throw new Error(`Invalid category/resource: ${entry.id}`);
        if (!['VERIFIED', 'UNVERIFIED'].includes(entry.verification)) throw new Error(`Missing verification: ${entry.id}`);
        if (!Array.isArray(entry.command) || !entry.command.length || entry.command.some(value => typeof value !== 'string' || !value)) {
            throw new Error(`Invalid command: ${entry.id}`);
        }
        if (!Number.isFinite(entry.timeout_seconds) || entry.timeout_seconds <= 0 || entry.timeout_seconds > 7200) throw new Error(`Invalid timeout: ${entry.id}`);
        if (!entry.cwd || !entry.oracle?.source || !entry.oracle.description || !Array.isArray(entry.required_targets) ||
            !Array.isArray(entry.required_paths) || !entry.environment || typeof entry.environment !== 'object' || Array.isArray(entry.environment)) {
            throw new Error(`Incomplete execution contract: ${entry.id}`);
        }
        if (entry.category === 'GPU' && entry.resource !== 'Gpu' || entry.category === 'Editor' && entry.resource !== 'Desktop') {
            throw new Error(`Unsafe resource: ${entry.id}`);
        }
        for (const value of [...entry.command, entry.cwd, ...entry.required_paths, ...Object.values(entry.environment)]) {
            if (typeof value !== 'string') throw new Error(`Non-string path/env: ${entry.id}`);
            for (const match of value.matchAll(/\$\{([^}]+)\}/g)) if (!kVariables.includes(match[1])) throw new Error(`Unknown placeholder: ${match[1]}`);
        }
        if (worktree) {
            const source = path.resolve(worktree, entry.oracle.source);
            const relative = path.relative(path.resolve(worktree), source);
            if (relative.startsWith('..') || path.isAbsolute(relative) || !fs.statSync(source).isFile()) throw new Error(`Invalid oracle source: ${entry.id}`);
        }
    }
    return manifest;
}

export function ParseArgs(args) {
    const options = { command: args.shift() ?? 'list', manifest: kDefaultManifest, variables: {}, ids: [] };
    while (args.length) {
        const name = args.shift();
        const value = args.shift();
        if (!value) throw new Error(`Missing option value: ${name}`);
        if (name === '--manifest') options.manifest = value;
        else if (name === '--id') options.ids.push(value);
        else if (name === '--var') {
            const index = value.indexOf('=');
            const key = value.slice(0, index);
            if (index < 1 || !kVariables.includes(key)) throw new Error(`Invalid variable: ${value}`);
            options.variables[key] = value.slice(index + 1);
        } else throw new Error(`Unknown option: ${name}`);
    }
    return options;
}

export function Main(args) {
    const options = ParseArgs(args);
    const manifest = LoadManifest(options.manifest, options.variables.worktree);
    if (!['list', 'validate'].includes(options.command)) throw new Error(`Unknown command: ${options.command}`);
    for (const id of options.ids) if (!manifest.cases.some(entry => entry.id === id)) throw new Error(`Unknown case id: ${id}`);
    const cases = manifest.cases.filter(entry => !options.ids.length || options.ids.includes(entry.id));
    if (options.command === 'validate') {
        if (Object.keys(options.variables).length > 1) for (const entry of cases) {
            for (const value of [...entry.command, entry.cwd, ...entry.required_paths]) Expand(value, options.variables);
        }
        console.log(JSON.stringify({ schema_version: 1, status: 'PASS', cases: cases.length, categories: [...new Set(cases.map(entry => entry.category))] }));
    } else console.log(JSON.stringify({ schema_version: 1, cases }, null, 2));
    return 0;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    try { process.exitCode = Main(process.argv.slice(2)); }
    catch (error) { console.error(error.message); process.exitCode = 2; }
}
