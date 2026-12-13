file(MAKE_DIRECTORY "${TEST_DIR}")
string(RANDOM LENGTH 32 ALPHABET 0123456789abcdef scratch_id)
set(scratch "${TEST_DIR}/run-${scratch_id}")
execute_process(COMMAND mkdir "${scratch}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "cannot create fresh scratch ${scratch}: ${error}")
endif()
set(TEST_DIR "${scratch}")
message(STATUS "represented_emit_cli scratch: ${TEST_DIR}")

function(run_case name expected)
    execute_process(COMMAND "${SOL_EXECUTABLE}" emit-wasm ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    file(WRITE "${TEST_DIR}/${name}.stdout" "${out}")
    file(WRITE "${TEST_DIR}/${name}.stderr" "${err}")
    if(NOT "${result}" STREQUAL "${expected}" OR NOT out STREQUAL "")
        message(FATAL_ERROR "${name}: exit=${result}, stdout=${out}, stderr=${err}")
    endif()
    set("${name}_error" "${err}" PARENT_SCOPE)
endfunction()

set(accept "${FIXTURE_DIR}/p44_guard_call/accept")
set(runtime_input "${CMAKE_CURRENT_LIST_DIR}/runtime_input")
set(runtime_threshold "${CMAKE_CURRENT_LIST_DIR}/runtime_threshold")
set(plain_branch "${CMAKE_CURRENT_LIST_DIR}/plain_branch")
set(product_inputs "${CMAKE_CURRENT_LIST_DIR}/product_inputs")
set(output "${TEST_DIR}/missing.wasm")
run_case(missing 2 --represented)
run_case(missing_output 2 --represented "${accept}" -o)
run_case(duplicate 2 --represented --represented "${accept}" -o "${output}")
run_case(misplaced 2 "${accept}" --represented -o "${output}")
run_case(extra 2 --represented "${accept}" -o "${output}" --represented)
run_case(flag_output 2 --represented "${accept}" -o --represented)
run_case(flag_operand 2 --bad -o "${output}")
run_case(dash_output 2 --represented "${accept}" -o -)
foreach(case IN ITEMS missing missing_output duplicate misplaced extra flag_output flag_operand dash_output)
    if(NOT ${case}_error MATCHES "sol emit-wasm \\[--represented\\] <package-directory> -o <file>")
        message(FATAL_ERROR "${case}: missing emit-wasm usage: ${${case}_error}")
    endif()
endforeach()
if(EXISTS "${output}")
    message(FATAL_ERROR "malformed usage created output")
endif()

if(NOT WASM_ENABLED)
    run_case(disabled_scalar 1 "${accept}" -o "${TEST_DIR}/scalar.wasm")
    run_case(disabled_represented 1 --represented "${accept}" -o "${TEST_DIR}/represented.wasm")
    foreach(case IN ITEMS disabled_scalar disabled_represented)
        if(NOT ${case}_error MATCHES "Wasm backend is disabled \\(SOL_ENABLE_WASM_BACKEND=OFF\\)")
            message(FATAL_ERROR "${case}: ${${case}_error}")
        endif()
    endforeach()
    if(EXISTS "${TEST_DIR}/scalar.wasm" OR EXISTS "${TEST_DIR}/represented.wasm")
        message(FATAL_ERROR "disabled backend created an artifact")
    endif()
    return()
endif()

file(MAKE_DIRECTORY "${TEST_DIR}/one_arg")
file(WRITE "${TEST_DIR}/one_arg/main.sol"
    "module example.one_arg\n@entry\npublic function launch(n: Int64) -> Int64 effects { pure } { return n }\n")
run_case(shape 0 --represented "${TEST_DIR}/one_arg" -o "${TEST_DIR}/shape.wasm")
if(NOT EXISTS "${TEST_DIR}/shape.wasm")
    message(FATAL_ERROR "represented one-argument artifact missing")
endif()
run_case(scalar_arg 0 "${TEST_DIR}/one_arg" -o "${TEST_DIR}/scalar_arg.wasm")
if(NOT EXISTS "${TEST_DIR}/scalar_arg.wasm")
    message(FATAL_ERROR "scalar argument emission missing")
endif()
run_case(unflagged 1 "${accept}" -o "${TEST_DIR}/unflagged.wasm")
if(NOT unflagged_error MATCHES "unsupported scalar Wasm closure"
    OR EXISTS "${TEST_DIR}/unflagged.wasm")
    message(FATAL_ERROR "unflagged MATCH mismatch: ${unflagged_error}")
endif()
run_case(runtime_unflagged 1 "${runtime_input}" -o "${TEST_DIR}/runtime_unflagged.wasm")
if(NOT runtime_unflagged_error MATCHES "unsupported scalar Wasm closure"
    OR EXISTS "${TEST_DIR}/runtime_unflagged.wasm")
    message(FATAL_ERROR "unflagged runtime input mismatch: ${runtime_unflagged_error}")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/two_args" "${TEST_DIR}/three_args" "${TEST_DIR}/unit" "${TEST_DIR}/hosted")
file(WRITE "${TEST_DIR}/two_args/main.sol"
    "module example.two_args\n@entry\npublic function launch(a: Int64, b: Int64) -> Int64 effects { pure } { return a + b }\n")
file(WRITE "${TEST_DIR}/three_args/main.sol"
    "module example.three_args\n@entry\npublic function launch(a: Int64, b: Int64, c: Int64) -> Int64 effects { pure } { return a + b + c }\n")
file(WRITE "${TEST_DIR}/unit/main.sol"
    "module example.unit\n@entry\npublic function launch() -> () effects { pure } { return () }\n")
file(WRITE "${TEST_DIR}/hosted/main.sol"
    "module example.hosted\ncapability Arguments { function count() -> Int64 effects { process.arguments.count<Self> } }\n@entry\npublic function launch(arguments: capability Arguments) -> Int64 effects { process.arguments.count<arguments> } { return arguments.count() }\n")
run_case(two_args 0 --represented "${TEST_DIR}/two_args" -o "${TEST_DIR}/two_args.wasm")
if(NOT EXISTS "${TEST_DIR}/two_args.wasm")
    message(FATAL_ERROR "two_args: represented artifact missing")
endif()
run_case(two_args_scalar 0 "${TEST_DIR}/two_args" -o "${TEST_DIR}/two_args_scalar.wasm")
run_case(plain_branch 0 --represented "${plain_branch}" -o "${TEST_DIR}/plain_branch.wasm")
run_case(product_inputs 0 --represented "${product_inputs}" -o "${TEST_DIR}/product_inputs.wasm")
run_case(product_unflagged 1 "${product_inputs}" -o "${TEST_DIR}/product_unflagged.wasm")
if(NOT product_unflagged_error MATCHES "unsupported scalar Wasm closure"
    OR EXISTS "${TEST_DIR}/product_unflagged.wasm")
    message(FATAL_ERROR "unflagged product mismatch: ${product_unflagged_error}")
endif()
run_case(three_args 1 --represented "${TEST_DIR}/three_args" -o "${TEST_DIR}/three_args.wasm")
if(NOT three_args_error MATCHES "SOL-ENTRY-003" OR EXISTS "${TEST_DIR}/three_args.wasm")
    message(FATAL_ERROR "three_args: entry arity mismatch: ${three_args_error}")
endif()
foreach(case IN ITEMS unit hosted)
    run_case(${case} 1 --represented "${TEST_DIR}/${case}" -o "${TEST_DIR}/${case}.wasm")
    if(NOT ${case}_error MATCHES "--represented requires @entry returning Int64 with zero parameters or one or two owned Int64 parameters"
        OR EXISTS "${TEST_DIR}/${case}.wasm")
        message(FATAL_ERROR "${case}: shape mismatch: ${${case}_error}")
    endif()
endforeach()
run_case(threshold_unflagged 1 "${runtime_threshold}" -o "${TEST_DIR}/threshold_unflagged.wasm")
if(NOT threshold_unflagged_error MATCHES "unsupported scalar Wasm closure"
    OR EXISTS "${TEST_DIR}/threshold_unflagged.wasm")
    message(FATAL_ERROR "unflagged threshold mismatch: ${threshold_unflagged_error}")
endif()
run_case(runtime_threshold 0 --represented "${runtime_threshold}" -o "${TEST_DIR}/runtime_threshold.wasm")
foreach(pair IN ITEMS "8,2,4" "8,8,7" "2,2,7" "8,0,fail" "8,2,4")
    string(REPLACE "," ";" values "${pair}")
    list(GET values 0 input)
    list(GET values 1 threshold)
    list(GET values 2 expected)
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${input}" "--i64=${threshold}" "${runtime_threshold}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    message(STATUS "threshold native ${input},${threshold}: exit=${result} stdout=[${out}] stderr=[${err}]")
    if(expected STREQUAL "fail")
        if(NOT result EQUAL 1 OR NOT out STREQUAL "" OR NOT err MATCHES "SOL-RUNTIME-DIVISION-BY-ZERO")
            message(FATAL_ERROR "threshold native failure mismatch")
        endif()
    elseif(NOT result EQUAL 0 OR NOT out STREQUAL "${expected}\n")
        message(FATAL_ERROR "threshold native result mismatch")
    endif()
endforeach()
execute_process(COMMAND "${SOL_EXECUTABLE}" run --i64=invalid "${runtime_input}"
    RESULT_VARIABLE invalid_result OUTPUT_VARIABLE invalid_out ERROR_VARIABLE invalid_err)
if(NOT invalid_result EQUAL 2 OR NOT invalid_out STREQUAL "" OR NOT invalid_err MATCHES "--i64")
    message(FATAL_ERROR "invalid runtime input: ${invalid_result} ${invalid_out} ${invalid_err}")
endif()
run_case(runtime_input 0 --represented "${runtime_input}" -o "${TEST_DIR}/runtime_input.wasm")
if(NOT EXISTS "${TEST_DIR}/runtime_input.wasm")
    message(FATAL_ERROR "runtime input artifact missing")
endif()
foreach(value IN ITEMS 2 4 0 2)
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${value}" "${runtime_input}"
        RESULT_VARIABLE native_result OUTPUT_VARIABLE native_out ERROR_VARIABLE native_err)
    if(value EQUAL 0)
        if(NOT native_result EQUAL 1 OR NOT native_err MATCHES "SOL-RUNTIME-DIVISION-BY-ZERO")
            message(FATAL_ERROR "native ${value}: ${native_result} ${native_out} ${native_err}")
        endif()
    elseif(NOT native_result EQUAL 0 OR (value EQUAL 2 AND NOT native_out STREQUAL "42\n")
        OR (value EQUAL 4 AND NOT native_out STREQUAL "7\n"))
        message(FATAL_ERROR "native ${value}: ${native_result} ${native_out} ${native_err}")
    endif()
endforeach()

foreach(case IN ITEMS accept decline divide_zero)
    run_case(${case} 0 --represented "${FIXTURE_DIR}/p44_guard_call/${case}"
        -o "${TEST_DIR}/${case}.wasm")
    if(NOT EXISTS "${TEST_DIR}/${case}.wasm")
        message(FATAL_ERROR "${case}: artifact missing")
    endif()
    file(READ "${TEST_DIR}/${case}.wasm" magic OFFSET 0 LIMIT 8 HEX)
    if(NOT magic STREQUAL "0061736d01000000")
        message(FATAL_ERROR "${case}: invalid Wasm header ${magic}")
    endif()
endforeach()
run_case(reject 1 --represented "${FIXTURE_DIR}/p44_guard_call_reject"
    -o "${TEST_DIR}/reject.wasm")
if(NOT reject_error MATCHES "wasm-p43" OR EXISTS "${TEST_DIR}/reject.wasm")
    message(FATAL_ERROR "reject fixture mismatch: ${reject_error}")
endif()

set(sentinel "${TEST_DIR}/sentinel.wasm")
file(WRITE "${sentinel}" "sentinel content\n")
file(SHA256 "${sentinel}" before)
run_case(existing 1 --represented "${accept}" -o "${sentinel}")
file(SHA256 "${sentinel}" after)
if(NOT existing_error MATCHES "output already exists" OR NOT before STREQUAL after)
    message(FATAL_ERROR "sentinel changed or missing diagnostic: ${existing_error}")
endif()
set(link "${TEST_DIR}/dangling.wasm")
set(target "${TEST_DIR}/never-created.wasm")
execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${target}" "${link}"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "cannot create dangling symlink")
endif()
run_case(dangling 1 --represented "${accept}" -o "${link}")
if(NOT dangling_error MATCHES "output already exists" OR NOT IS_SYMLINK "${link}"
    OR EXISTS "${target}")
    message(FATAL_ERROR "dangling symlink changed: ${dangling_error}")
endif()
file(READ_SYMLINK "${link}" actual_target)
if(NOT actual_target STREQUAL target)
    message(FATAL_ERROR "dangling symlink target changed")
endif()
file(GLOB remnants "${TEST_DIR}/.sol-wasm-*")
if(remnants)
    message(FATAL_ERROR "staging remnants: ${remnants}")
endif()

if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    file(WRITE "${TEST_DIR}/represented.js" [=[
const fs = require('fs');
const assert = require('assert');
function inspect(path, expected, expectedCode) {
    const module_ = new WebAssembly.Module(fs.readFileSync(path));
    assert.deepStrictEqual(WebAssembly.Module.imports(module_), []);
    const exports = WebAssembly.Module.exports(module_);
    const functions = exports.filter(e => e.kind === 'function');
    assert.strictEqual(functions.length, 1);
    assert.match(functions[0].name, /^sol\.e1\./);
    assert.deepStrictEqual(exports.map(e => [e.name, e.kind]).sort(), [
        [functions[0].name, 'function'],
        ['sol.memory.v1', 'memory'],
        ['sol.p43.failure_code.unstable', 'global'],
        ['sol.p43.failure_site.unstable', 'global'],
    ].sort());
    const instance = new WebAssembly.Instance(module_);
    const run = instance.exports[functions[0].name];
    const code = instance.exports['sol.p43.failure_code.unstable'];
    const site = instance.exports['sol.p43.failure_site.unstable'];
    assert.strictEqual(run.length, 0);
    code.value = 99; site.value = 99;
    assert.strictEqual(run(), expected);
    assert.strictEqual(code.value, expectedCode);
    if (expectedCode === 0) assert.strictEqual(site.value, 0);
    else assert.ok(site.value > 0);
    console.log(`${path}: ${expected}/${code.value}/${site.value}`);
    return {module_, site: site.value};
}
inspect(process.argv[2], 42n, 0);
inspect(process.argv[3], 7n, 0);
const failure = inspect(process.argv[4], 0n, 3);
const sections = WebAssembly.Module.customSections(failure.module_, 'sol.p43.provenance.v1');
assert.strictEqual(sections.length, 1);
const b = Buffer.from(sections[0]);
let pos = 0;
function bytes(n) {
    assert.ok(n >= 0 && pos + n <= b.length);
    const value = b.subarray(pos, pos + n); pos += n; return value;
}
function u32() { const v = bytes(4).readUInt32LE(); return v; }
function text() { return bytes(u32()).toString('utf8'); }
assert.strictEqual(bytes(4).toString('ascii'), 'P43P');
assert.strictEqual(u32(), 1);
const count = u32();
const records = [];
for (let i = 0; i < count; ++i) {
    const header = bytes(4);
    assert.strictEqual(header.readUInt16LE(2), 0);
    records.push({tag: header[0], kind: header[1], path: text(), start: u32(),
        end: u32(), symbol: text(), ordinal: u32()});
}
assert.strictEqual(pos, b.length);
assert.ok(failure.site <= records.length);
const record = records[failure.site - 1];
assert.strictEqual(record.tag, 3);
assert.strictEqual(record.kind, 0);
assert.strictEqual(record.path, 'main.sol');
assert.strictEqual(record.start, 148);
assert.strictEqual(record.end, 153);
const source = fs.readFileSync(process.argv[5]);
assert.strictEqual(source.subarray(record.start, record.end).toString(), '8 / n');
const guard = records.filter(r => r.tag === 2 && r.path === 'main.sol'
    && source.subarray(r.start, r.end).toString().includes('function guard('));
assert.strictEqual(guard.length, 1);
assert.strictEqual(record.symbol, guard[0].symbol);
assert.ok(!source.subarray(guard[0].start, guard[0].end).toString().includes('function launch('));
console.log(`failure record: IMAGE_ARITHMETIC ${record.path}[${record.start},${record.end}) helper guard`);
const inputModule = new WebAssembly.Module(fs.readFileSync(process.argv[6]));
assert.deepStrictEqual(WebAssembly.Module.imports(inputModule), []);
const inputExports = WebAssembly.Module.exports(inputModule);
const inputFunctions = inputExports.filter(e => e.kind === 'function');
assert.strictEqual(inputFunctions.length, 1);
assert.match(inputFunctions[0].name, /^sol\.e1\./);
assert.deepStrictEqual(inputExports.map(e => [e.name, e.kind]).sort(), [
    [inputFunctions[0].name, 'function'], ['sol.memory.v1', 'memory'],
    ['sol.p43.failure_code.unstable', 'global'], ['sol.p43.failure_site.unstable', 'global'],
].sort());
const inputInstance = new WebAssembly.Instance(inputModule);
const inputRun = inputInstance.exports[inputFunctions[0].name];
const inputCode = inputInstance.exports['sol.p43.failure_code.unstable'];
const inputSite = inputInstance.exports['sol.p43.failure_site.unstable'];
assert.strictEqual(inputRun.length, 1);
inputCode.value = 99; inputSite.value = 99;
for (const [input, expected, expectedCode] of [[2n,42n,0],[4n,7n,0],[0n,0n,3],[2n,42n,0]]) {
    assert.strictEqual(inputRun(input), expected);
    assert.strictEqual(inputCode.value, expectedCode);
    if (expectedCode === 0) assert.strictEqual(inputSite.value, 0);
    else {
        const sections = WebAssembly.Module.customSections(inputModule, 'sol.p43.provenance.v1');
        assert.strictEqual(sections.length, 1);
        const data = Buffer.from(sections[0]); let cursor = 0;
        const take = n => { assert.ok(cursor + n <= data.length); const v = data.subarray(cursor, cursor+n); cursor += n; return v; };
        const u = () => take(4).readUInt32LE(), text = () => take(u()).toString('utf8');
        assert.strictEqual(take(4).toString('ascii'), 'P43P'); assert.strictEqual(u(), 1);
        const n = u(), rows = [];
        for (let i = 0; i < n; ++i) {
            const h = take(4); assert.strictEqual(h.readUInt16LE(2), 0);
            rows.push({tag:h[0], kind:h[1], path:text(), start:u(), end:u(), symbol:text(), ordinal:u()});
        }
        assert.strictEqual(cursor, data.length);
        const row = rows[inputSite.value - 1], inputSource = fs.readFileSync(process.argv[7]);
        assert.ok(row); assert.strictEqual(row.tag, 3); assert.strictEqual(row.kind, 0);
        assert.strictEqual(row.path, 'main.sol');
        assert.strictEqual(inputSource.subarray(row.start, row.end).toString(), '8 / n');
        const guards = rows.filter(r => r.tag === 2 && r.path === 'main.sol'
            && inputSource.subarray(r.start, r.end).toString().includes('function guard('));
        assert.strictEqual(guards.length, 1); assert.strictEqual(row.symbol, guards[0].symbol);
    }
    console.log(`runtime input ${input}: ${expected}/${inputCode.value}/${inputSite.value}`);
}
const thresholdModule = new WebAssembly.Module(fs.readFileSync(process.argv[8]));
assert.deepStrictEqual(WebAssembly.Module.imports(thresholdModule), []);
const thresholdExports = WebAssembly.Module.exports(thresholdModule);
const thresholdFunctions = thresholdExports.filter(e => e.kind === 'function');
assert.strictEqual(thresholdFunctions.length, 1);
assert.match(thresholdFunctions[0].name, /^sol\.e1\./);
assert.deepStrictEqual(thresholdExports.map(e => [e.name,e.kind]).sort(), [
    [thresholdFunctions[0].name,'function'], ['sol.memory.v1','memory'],
    ['sol.p43.failure_code.unstable','global'], ['sol.p43.failure_site.unstable','global'],
].sort());
const thresholdInstance = new WebAssembly.Instance(thresholdModule);
const thresholdRun = thresholdInstance.exports[thresholdFunctions[0].name];
const thresholdCode = thresholdInstance.exports['sol.p43.failure_code.unstable'];
const thresholdSite = thresholdInstance.exports['sol.p43.failure_site.unstable'];
assert.strictEqual(thresholdRun.length, 2);
const thresholdSections = WebAssembly.Module.customSections(thresholdModule, 'sol.p43.provenance.v1');
assert.strictEqual(thresholdSections.length, 1);
const data = Buffer.from(thresholdSections[0]); let cursor = 0;
const take = n => { assert.ok(cursor+n <= data.length); const v = data.subarray(cursor,cursor+n); cursor += n; return v; };
const u = () => take(4).readUInt32LE(), txt = () => take(u()).toString('utf8');
assert.strictEqual(take(4).toString('ascii'), 'P43P'); assert.strictEqual(u(), 1);
const rows = [];
for (let i = 0, n = u(); i < n; ++i) {
    const h = take(4); assert.strictEqual(h.readUInt16LE(2), 0);
    rows.push({tag:h[0], kind:h[1], path:txt(), start:u(), end:u(), symbol:txt(), ordinal:u()});
}
assert.strictEqual(cursor, data.length);
for (const [a,b,expected,code] of [[8n,2n,4n,0],[8n,8n,7n,0],[2n,2n,7n,0],[8n,0n,0n,3],[8n,2n,4n,0]]) {
    assert.strictEqual(thresholdRun(a,b), expected);
    assert.strictEqual(thresholdCode.value, code);
    if (code === 0) assert.strictEqual(thresholdSite.value, 0);
    else {
        const row = rows[thresholdSite.value-1], source = fs.readFileSync(process.argv[9]);
        assert.ok(row); assert.strictEqual(row.tag,3); assert.strictEqual(row.kind,0);
        assert.strictEqual(row.path,'main.sol');
        assert.strictEqual(source.subarray(row.start,row.end).toString(), 'n / threshold');
        const entries = rows.filter(r => r.tag === 2 && r.path === 'main.sol'
            && source.subarray(r.start,r.end).toString().includes('function launch('));
        assert.strictEqual(entries.length,1); assert.strictEqual(row.symbol,entries[0].symbol);
    }
    console.log(`runtime threshold ${a},${b}: ${expected}/${thresholdCode.value}/${thresholdSite.value}`);
}
for (const [path,args,expected] of [[process.argv[10],[5n],5n],[process.argv[11],[5n,6n],11n]]) {
    const scalar = new WebAssembly.Module(fs.readFileSync(path));
    const functions = WebAssembly.Module.exports(scalar).filter(e => e.kind === 'function');
    assert.strictEqual(functions.length, 1);
    const exports = new WebAssembly.Instance(scalar).exports;
    assert.strictEqual(exports[functions[0].name](...args), expected);
    assert.strictEqual(exports['sol.p42.failure_code.unstable'].value, 0);
    assert.strictEqual(exports['sol.p42.failure_site.unstable'].value, 0);
    console.log(`scalar ${args.join(',')}: ${expected}/0/0`);
}
for (const [path,sourcePath,arity,cases,division,owner] of [
    [process.argv[12],process.argv[13],1,[[[-1n],7n,0],[[2n],42n,0],[[0n],0n,3],[[2n],42n,0]],'84 / n','launch'],
    [process.argv[14],process.argv[15],2,[[[84n,2n],42n,0],[[2n,84n],0n,0],[[84n,0n],0n,3],[[84n,2n],42n,0]],'pair.left / pair.right','divide'],
]) {
    const mod = new WebAssembly.Module(fs.readFileSync(path));
    assert.deepStrictEqual(WebAssembly.Module.imports(mod), []);
    const exp = WebAssembly.Module.exports(mod), funcs = exp.filter(e => e.kind === 'function');
    assert.strictEqual(funcs.length, 1); assert.match(funcs[0].name, /^sol\.e1\./);
    assert.deepStrictEqual(exp.map(e => [e.name,e.kind]).sort(), [
        [funcs[0].name,'function'], ['sol.memory.v1','memory'],
        ['sol.p43.failure_code.unstable','global'], ['sol.p43.failure_site.unstable','global'],
    ].sort());
    const e = new WebAssembly.Instance(mod).exports, run = e[funcs[0].name];
    const code = e['sol.p43.failure_code.unstable'], site = e['sol.p43.failure_site.unstable'];
    assert.strictEqual(run.length, arity);
    const sections = WebAssembly.Module.customSections(mod,'sol.p43.provenance.v1');
    assert.strictEqual(sections.length,1);
    const bytes = Buffer.from(sections[0]); let pos = 0;
    const read = n => { assert.ok(pos+n <= bytes.length); const v=bytes.subarray(pos,pos+n); pos+=n; return v; };
    const number = () => read(4).readUInt32LE(), text = () => read(number()).toString('utf8');
    assert.strictEqual(read(4).toString('ascii'),'P43P'); assert.strictEqual(number(),1);
    const records=[];
    for (let i=0,n=number(); i<n; ++i) {
        const h=read(4); assert.strictEqual(h.readUInt16LE(2),0);
        records.push({tag:h[0],kind:h[1],path:text(),start:number(),end:number(),symbol:text(),ordinal:number()});
    }
    assert.strictEqual(pos,bytes.length);
    const source=fs.readFileSync(sourcePath);
    for (const [args,value,expectedCode] of cases) {
        assert.strictEqual(run(...args),value); assert.strictEqual(code.value,expectedCode);
        if (!expectedCode) assert.strictEqual(site.value,0);
        else {
            const row=records[site.value-1]; assert.ok(row);
            assert.strictEqual(row.tag,3); assert.strictEqual(row.kind,0); assert.strictEqual(row.path,'main.sol');
            assert.strictEqual(source.subarray(row.start,row.end).toString(),division);
            const owners=records.filter(r => r.tag===2 && r.path==='main.sol'
                && source.subarray(r.start,r.end).toString().includes(`function ${owner}(`));
            assert.strictEqual(owners.length,1); assert.strictEqual(row.symbol,owners[0].symbol);
        }
        console.log(`${path} ${args.join(',')}: ${value}/${code.value}/${site.value}`);
    }
}
]=])
    set(node_command "$ENV{SOL_TEST_NODE_COMMAND}")
    execute_process(COMMAND ${node_command} "${TEST_DIR}/represented.js"
        "${TEST_DIR}/accept.wasm" "${TEST_DIR}/decline.wasm" "${TEST_DIR}/divide_zero.wasm"
        "${FIXTURE_DIR}/p44_guard_call/divide_zero/main.sol"
        "${TEST_DIR}/runtime_input.wasm" "${runtime_input}/main.sol"
        "${TEST_DIR}/runtime_threshold.wasm" "${runtime_threshold}/main.sol"
        "${TEST_DIR}/scalar_arg.wasm" "${TEST_DIR}/two_args_scalar.wasm"
        "${TEST_DIR}/plain_branch.wasm" "${plain_branch}/main.sol"
        "${TEST_DIR}/product_inputs.wasm" "${product_inputs}/main.sol"
        RESULT_VARIABLE node_result OUTPUT_VARIABLE node_out ERROR_VARIABLE node_err)
    file(WRITE "${TEST_DIR}/node.stdout" "${node_out}")
    file(WRITE "${TEST_DIR}/node.stderr" "${node_err}")
    message(STATUS "represented Node output:\n${node_out}Node files: ${TEST_DIR}")
    if(NOT "${node_result}" STREQUAL "0")
        message(FATAL_ERROR "represented Node failed: ${node_result} ${node_out} ${node_err}")
    endif()
else()
    message(STATUS "represented Node execution NOT RUN (SOL_TEST_NODE_COMMAND unset)")
endif()
