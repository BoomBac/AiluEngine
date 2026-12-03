const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

async function Run() {
    const [app_root, base_file, evidence] = process.argv.slice(2);
    const textmate = require(path.join(app_root, 'node_modules.asar/vscode-textmate'));
    const oniguruma = require(path.join(app_root, 'node_modules.asar/vscode-oniguruma'));
    const wasm = fs.readFileSync(path.join(app_root, 'node_modules.asar.unpacked/vscode-oniguruma/release/onig.wasm'));
    await oniguruma.loadWASM(wasm.buffer.slice(wasm.byteOffset, wasm.byteOffset + wasm.byteLength));
    const injection_file = path.resolve(__dirname, '../syntaxes/ailu-metadata.tmLanguage.json');
    const injection = JSON.parse(fs.readFileSync(injection_file, 'utf8'));
    const CreateGrammar = async enabled => new textmate.Registry({
        onigLib: Promise.resolve({createOnigScanner: patterns => new oniguruma.OnigScanner(patterns),
            createOnigString: value => new oniguruma.OnigString(value)}),
        getInjections: scope => enabled && scope === 'source.hlsl' ? [injection.scopeName] : [],
        loadGrammar: async scope => scope === 'source.hlsl' ? textmate.parseRawGrammar(fs.readFileSync(base_file, 'utf8'), base_file)
            : scope === injection.scopeName ? injection : null
    }).loadGrammar('source.hlsl');
    const baseline = await CreateGrammar(false);
    const grammar = await CreateGrammar(true);
    const Tokenize = (grammar, text) => {
        let stack = textmate.INITIAL;
        return text.split(/\r?\n/).map(line => {
            const result = grammar.tokenizeLine(line, stack);
            stack = result.ruleStack;
            return result.tokens.map(token => ({text: line.slice(token.startIndex, token.endIndex), scopes: token.scopes}));
        });
    };
    const fields = ['name', 'vert', 'pixel', 'geometry', 'Cull', 'Queue', 'Topology', 'Blend', 'Fill', 'ZTest', 'ZWrite',
        'Stencil', 'ColorMask', 'Conservative', 'multi_compile'];
    const lines = ['//name: ordinary comment', '//info begin', '//pass begin::',
        ...fields.map(key => key === 'multi_compile' ? '//multi_compile _ FOG' : `//${key}: value`),
        '//unknown_field: value', '//pass end::', '//properties', '//{', '//[HDR] _Tint("Tint", Color) = (1,1,1,1)', '//}',
        '//info end', '//name: ordinary comment', 'float4 Main(float4 input:POSITION):SV_Position{return input;}',
        '/*', '//info begin', '//pass begin::', '//name: block comment', '//pass end::', '//info end', '*/'];
    for (const newline of ['\n', '\r\n']) {
        const result = Tokenize(grammar, lines.join(newline));
        const original = Tokenize(baseline, lines.join(newline));
        for (const [index, field] of fields.entries()) {
            const colored = result[index + 3].filter(token => token.scopes.some(scope => scope.endsWith(`.ailu.${field.toLowerCase()}.hlsl`)));
            assert.equal(colored.length, 2, `Key and value must both be colored: ${field}`);
            assert.equal(colored[0].text, field);
        }
        assert.ok(result[18].some(token => token.scopes.includes('invalid.illegal.ailu.field.hlsl')));
        assert.ok(result[22].some(token => token.scopes.includes('storage.modifier.ailu.property.hlsl')));
        assert.ok(result[22].some(token => token.scopes.includes('support.type.ailu.property.hlsl')));
        for (const index of [0, 25, 26, 27, 28, 29, 30, 31, 32, 33]) assert.deepEqual(result[index], original[index], `Outside metadata: ${index}`);
    }
    const shader = fs.readFileSync(path.resolve(__dirname, '../../../Engine/Res/Shaders/hlsl/blit.hlsl'), 'utf8');
    const actual = Tokenize(grammar, shader);
    const original = Tokenize(baseline, shader);
    const colored = actual.flat().filter(token => token.scopes.some(scope => /\.ailu\.(name|vert|pixel|cull|queue|fill|ztest|zwrite)\.hlsl$/.test(scope)));
    const source_lines = shader.split(/\r?\n/);
    const metadata_end = source_lines.findIndex(line => line.trim() === '//info end');
    assert.ok(metadata_end >= 0, 'Production blit source must contain a bounded metadata block');
    const field_count = source_lines.slice(0, metadata_end).filter(line => /^\s*\/\/\s*(name|vert|pixel|cull|queue|fill|ztest|zwrite)\s*:/i.test(line)).length;
    assert.equal(colored.length, field_count * 2, 'Every actual blit metadata field must color its key and value');
    for (let line = metadata_end + 1; line < actual.length; ++line) assert.deepEqual(actual[line], original[line], `HLSL token regression: line ${line + 1}`);
    const alias = Tokenize(grammar, '//info bein\n//pass begin::\n//name: unicode_\u7740\u8272\n//pass end::\n//info end');
    assert.ok(!alias[2].some(token => token.scopes.includes('entity.name.function.ailu.name.hlsl')), 'Retired marker must not enter metadata scope');
    const canonical_unicode = Tokenize(grammar, '//info begin\n//pass begin::\n//name: unicode_\u7740\u8272\n//pass end::\n//info end');
    assert.ok(canonical_unicode[2].some(token => token.scopes.includes('entity.name.function.ailu.name.hlsl')));
    fs.mkdirSync(evidence, {recursive: true});
    fs.writeFileSync(path.join(evidence, 'grammar-result.json'), JSON.stringify({status: 'PASS', engine: app_root, base_grammar: base_file,
        checks: ['all 15 fields key/value', 'unknown field', 'property annotation/type', 'CRLF/LF', 'retired marker rejected/canonical Unicode',
            'ordinary/block comments unchanged', 'all current blit metadata fields', 'HLSL code scopes unchanged'], blit_field_count: field_count, blit_tokens: actual.slice(0, metadata_end + 1)}, null, 2));
    console.log(`TextMate injection PASS: 15 fields, properties, scope isolation, CRLF/Unicode, blit ${colored.length} tokens, HLSL unchanged.`);
}
Run().catch(error => {console.error(error); process.exitCode = 1;});
