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
run_case(shape 1 --represented "${TEST_DIR}/one_arg" -o "${TEST_DIR}/shape.wasm")
if(NOT shape_error MATCHES "--represented requires @entry returning Int64 with zero parameters"
    OR EXISTS "${TEST_DIR}/shape.wasm")
    message(FATAL_ERROR "represented shape mismatch: ${shape_error}")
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
]=])
    set(node_command "$ENV{SOL_TEST_NODE_COMMAND}")
    execute_process(COMMAND ${node_command} "${TEST_DIR}/represented.js"
        "${TEST_DIR}/accept.wasm" "${TEST_DIR}/decline.wasm" "${TEST_DIR}/divide_zero.wasm"
        "${FIXTURE_DIR}/p44_guard_call/divide_zero/main.sol"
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
