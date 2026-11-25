export interface VariantEnumeration {
    theory_count: string;
    enumerated: {index: number; options: string[]; defines: string[]}[];
    budget: number;
    truncated: boolean;
    cancelled: boolean;
    runtime_equivalence: false;
}

export async function EnumerateVariants(groups: string[][], budget: number, signal?: AbortSignal): Promise<VariantEnumeration> {
    if (!Number.isInteger(budget) || budget < 1 || budget > 10000) throw new Error("Variant budget must be an integer in [1, 10000].");
    if (groups.length > 1024 || groups.some(group => group.length === 0 || group.some(option => !/^(?:_|[A-Za-z_]\w*)$/.test(option))))
        throw new Error("Variant groups require nonempty lists of source keyword identifiers (maximum 1024 groups).");
    const theory = groups.reduce((count, group) => count * BigInt(group.length), 1n);
    const enumerated: VariantEnumeration["enumerated"] = [];
    const count = theory < BigInt(budget) ? Number(theory) : budget;
    for (let index = 0; index < count; ++index) {
        if (index % 64 === 0) await new Promise<void>(resolve => setImmediate(resolve));
        if (signal?.aborted) break;
        let remaining = index;
        const options = groups.map(group => { const option = group[remaining % group.length]; remaining = Math.floor(remaining / group.length); return option; });
        enumerated.push({index, options, defines: [...new Set(options.filter(option => option !== "_"))]});
    }
    return {theory_count: theory.toString(), enumerated, budget, truncated: BigInt(enumerated.length) < theory,
        cancelled: signal?.aborted ?? false, runtime_equivalence: false};
}
