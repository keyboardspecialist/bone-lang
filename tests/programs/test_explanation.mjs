// Runs every test of a module of tests the Bone compiler built (its exports
// named `test:N`, in the order of the tests) and prints, as JSON, each one's
// status and the module's explanation of a false test: the Text the exported
// global `bone_test_explanation` holds after the call (0 when there is none).
//
//     node test_explanation.mjs tests.wasm
//
// A test receives no capabilities, so every import traps if it is called.

import { readFileSync } from 'fs';

const module = new WebAssembly.Module(readFileSync(process.argv[2]));
const imports = {};
for (const { module: from, name, kind } of WebAssembly.Module.imports(module)) {
    if (kind !== 'function') throw new Error(`unexpected import ${from}.${name}`);
    imports[from] ??= {};
    imports[from][name] = () => { throw new Error(`the test called the import ${from}.${name}`); };
}
const { exports } = new WebAssembly.Instance(module, imports);
const decoder = new TextDecoder();
const textAt = (pointer) => {
    const address = Number(pointer);
    const view = new DataView(exports.memory.buffer);
    const length = Number(view.getBigInt64(address, true));
    return decoder.decode(new Uint8Array(exports.memory.buffer, address + 8, length));
};
const results = [];
for (const { name, kind } of WebAssembly.Module.exports(module)) {
    if (kind !== 'function' || !name.startsWith('test:')) continue;
    let status;
    let code = 0;
    try {
        status = exports[name]() === 1n ? 'passed' : 'false';
    } catch (error) {
        status = 'runtime_error';
        code = exports.bone_failure_code.value;
    }
    const explanation = exports.bone_test_explanation === undefined
        ? null : exports.bone_test_explanation.value;
    results.push({ name, status, code,
        explanation: explanation === null ? null : explanation === 0n ? '' : textAt(explanation) });
}
console.log(JSON.stringify(results));
