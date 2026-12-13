file(MAKE_DIRECTORY "${TEST_DIR}")

string(RANDOM LENGTH 32 ALPHABET 0123456789abcdef scratch_id)
set(scratch "${TEST_DIR}/run-${scratch_id}")
# mkdir is exclusive: an existing file, directory or symlink is never adopted.
execute_process(COMMAND mkdir "${scratch}"
    RESULT_VARIABLE scratch_result ERROR_VARIABLE scratch_error)
if(NOT "${scratch_result}" STREQUAL "0")
    message(FATAL_ERROR "cannot create fresh scratch ${scratch}: ${scratch_error}")
endif()
set(TEST_DIR "${scratch}")
message(STATUS "emit_wasm_cli scratch: ${TEST_DIR}")

function(run_case name expected)
    execute_process(COMMAND "${SOL_EXECUTABLE}" emit-wasm ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(name MATCHES "^panic_" OR name MATCHES "^scalar_panic_" OR name MATCHES "^scalar_loop_" OR name MATCHES "^scalar_factorial" OR name MATCHES "^scalar_recursive_" OR name MATCHES "^scalar_two_loops"
        OR name STREQUAL "unit_price_panic"
        OR name STREQUAL "unit_price_helper_panic" OR name MATCHES "^scalar_contract_")
        if(name MATCHES "^scalar_(panic|contract)_")
            string(JOIN "\n" command "${SOL_EXECUTABLE}" emit-wasm ${ARGN})
            file(WRITE "${TEST_DIR}/${name}_cli.command" "${command}\n")
        endif()
        file(WRITE "${TEST_DIR}/${name}_cli.stdout" "${out}")
        file(WRITE "${TEST_DIR}/${name}_cli.stderr" "${err}")
        file(WRITE "${TEST_DIR}/${name}_cli.exit" "${result}\n")
    endif()
    if(NOT "${result}" STREQUAL "${expected}" OR NOT out STREQUAL "")
        message(FATAL_ERROR "${name}: exit=${result}, stdout=${out}, stderr=${err}")
    endif()
    # The host-ABI evidence trace is test-hook opt-in and never a CLI output.
    if(err MATCHES "H37\t")
        message(FATAL_ERROR "${name}: evidence trace leaked to stderr: ${err}")
    endif()
    set("${name}_error" "${err}" PARENT_SCOPE)
endfunction()

set(valid "${FIXTURE_DIR}/p42_scalar_checked")
set(cycle "${FIXTURE_DIR}/p42_scalar_call_cycle")
set(no_entry "${FIXTURE_DIR}/p42_scalar_internal")
set(output "${TEST_DIR}/valid.wasm")
file(MAKE_DIRECTORY "${TEST_DIR}/scalar")
file(WRITE "${TEST_DIR}/scalar/main.sol"
    "module example.scalar\n@entry\npublic function launch(n: Int64) -> Int64 effects { pure } { return n }\n")
execute_process(COMMAND "${SOL_EXECUTABLE}" run "${TEST_DIR}/scalar"
    RESULT_VARIABLE run_result OUTPUT_VARIABLE run_output ERROR_VARIABLE run_error)
if(NOT "${run_result}" STREQUAL "2" OR NOT run_output STREQUAL ""
    OR NOT run_error STREQUAL "sol: entrypoint 'launch' takes 1 Int64 argument; pass each as --i64=VALUE\n")
    message(FATAL_ERROR "scalar sol run without --i64 must be a usage error: ${run_result} ${run_output} ${run_error}")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/price")
file(WRITE "${TEST_DIR}/price/main.sol"
    "module example.price\n@entry\npublic function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } { return price * quantity }\n")
execute_process(COMMAND "${SOL_EXECUTABLE}" run "${TEST_DIR}/price"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "2" OR NOT out STREQUAL ""
    OR NOT err STREQUAL "sol: entrypoint 'launch' takes 2 Int64 arguments; pass each as --i64=VALUE\n")
    message(FATAL_ERROR "two-input sol run without --i64 must be a usage error: ${result} ${out} ${err}")
endif()
execute_process(COMMAND "${SOL_EXECUTABLE}" check "${TEST_DIR}/price"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0" OR NOT err STREQUAL "" OR NOT out MATCHES "^checked ")
    message(FATAL_ERROR "two-input sol check must accept the scalar entry: ${result} ${out} ${err}")
endif()
execute_process(COMMAND "${SOL_EXECUTABLE}" run --i64=6 --i64=7 "${TEST_DIR}/price"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0" OR NOT out STREQUAL "42\n" OR NOT err STREQUAL "")
    message(FATAL_ERROR "two-input sol run with --i64 mismatch: ${result} ${out} ${err}")
endif()
run_case(usage 2 "${valid}")
run_case(option_operand 2 --bad -o "${output}")
run_case(stdout_operand 2 "${valid}" -o -)
run_case(extra 2 "${valid}" -o "${output}" extra)

if(NOT WASM_ENABLED)
    run_case(disabled 1 "${valid}" -o "${output}")
    if(NOT disabled_error MATCHES "Wasm backend is disabled \\(SOL_ENABLE_WASM_BACKEND=OFF\\)"
        OR EXISTS "${output}")
        message(FATAL_ERROR "disabled backend mismatch: ${disabled_error}")
    endif()
    return()
endif()

file(WRITE "${TEST_DIR}/contract_wat.js" [=[
const assert = require('assert');
const flat = text => text.replace(/\s+/g, '');
function image(text) {
    const sections = text.split('   (if\n    (i32.eq\n').slice(1);
    const blocks = new Map();
    let pc;
    for (const section of sections) {
        const header = section.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
        assert.ok(header);
        if (pc === undefined) pc = header[1];
        assert.strictEqual(header[1], pc);
        blocks.set(Number(header[2]), section);
    }
    return {pc, blocks};
}
function phase(section, imagePC) {
    const parts = flat(section).split(/\(if\(i32.eq\(local.get\$(\d+)\)\(i32.const(\d+)\)\)/);
    const selector = parts[1], blocks = new Map(), successors = new Map();
    assert.ok(selector && selector !== imagePC);
    assert.ok(parts[0].includes(`(local.set$${selector}(i32.const${parts[2]}))`));
    for (let i = 1; i < parts.length; i += 3) {
        assert.strictEqual(parts[i], selector);
        assert.ok(!blocks.has(parts[i+1]));
        blocks.set(parts[i+1], parts[i+2]);
        const sets = new RegExp(`\\(local.set\\$${selector}\\(i32.const(\\d+)\\)\\)`, 'g');
        successors.set(parts[i+1], [...parts[i+2].matchAll(sets)].map(m => m[1]));
    }
    const reaches = (from, to, seen = new Set()) => {
        if (from === to) return true;
        if (!blocks.has(from) || seen.has(from)) return false;
        seen.add(from);
        return successors.get(from).some(next => reaches(next, to, seen));
    };
    function where(needle) {
        const matches = [...blocks].filter(([, code]) => code.includes(needle));
        assert.strictEqual(matches.length, 1, needle);
        return matches[0][0];
    }
    function lazy(left, right, onTrue) {
        const first = where(left), second = where(right), code = blocks.get(first);
        const [yes, no] = successors.get(first);
        assert.strictEqual(successors.get(first).length, 2);
        assert.ok(code.includes(`(then(local.set$${selector}(i32.const${yes})))`)
            && code.includes(`(else(local.set$${selector}(i32.const${no})))`));
        assert.ok(first !== second && reaches(onTrue ? yes : no, second)
            && !reaches(onTrue ? no : yes, second), `${left} -> ${right}`);
    }
    return {lazy, where};
}
function functions(wat) {
    const matches = [...wat.matchAll(/^ \(func \$(\d+)(?=[ )\n])/gm)];
    const funcs = new Map(matches.map((m,i) => [m[1], wat.slice(m.index,
        i + 1 < matches.length ? matches[i+1].index : wat.length)]));
    const exported = wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1];
    const target = text => text.match(/\(call \$(\d+)/)[1];
    return {funcs, target, caller: funcs.get(target(funcs.get(exported)))};
}
module.exports = {flat, image, phase, functions};
]=])

foreach(recursion IN ITEMS entry mutual)
    run_case(scalar_recursive_${recursion} 0
        "${FIXTURE_DIR}/../emit_wasm_cli/scalar_recursive_${recursion}"
        -o "${TEST_DIR}/scalar_recursive_${recursion}.wasm")
    run_case(scalar_recursive_${recursion}_repeat 0
        "${FIXTURE_DIR}/../emit_wasm_cli/scalar_recursive_${recursion}"
        -o "${TEST_DIR}/scalar_recursive_${recursion}_repeat.wasm")
    file(SHA256 "${TEST_DIR}/scalar_recursive_${recursion}.wasm" hash)
    file(SHA256 "${TEST_DIR}/scalar_recursive_${recursion}_repeat.wasm" repeat_hash)
    if(NOT hash STREQUAL repeat_hash)
        message(FATAL_ERROR "recursive ${recursion} output is not deterministic")
    endif()
endforeach()

if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    file(WRITE "${TEST_DIR}/scalar_recursive.js" [=[
const fs = require('fs');
const [wasm, path, mode] = process.argv.slice(2);
const source = fs.readFileSync(path, 'utf8');
const mod = new WebAssembly.Module(fs.readFileSync(wasm));
const exported = WebAssembly.Module.exports(mod);
if (WebAssembly.Module.imports(mod).length || exported.filter(x => x.kind === 'function').length !== 1
    || exported.filter(x => x.kind === 'global').length !== 2 || exported.length !== 3) throw Error('ABI');
const sections = WebAssembly.Module.customSections(mod, 'sol.p42.provenance.v1');
if (sections.length !== 1) throw Error('section count');
const b = Buffer.from(sections[0]); let p = 0;
const text = n => { const v = b.subarray(p, p+n).toString('utf8'); p += n; return v; };
const u32 = () => { const v = b.readUInt32LE(p); p += 4; return v; };
if (text(4) !== 'P42P' || u32() !== 1) throw Error('header');
const count = u32(), records = [];
for (let i = 0; i < count; i++) {
  const tag = b[p++], kind = b[p++]; if (b[p++] || b[p++]) throw Error('reserved');
  records.push({tag,kind,path:text(u32()),start:u32(),end:u32(),symbol:text(u32()),ordinal:u32(),rank:i+1});
}
if (p !== b.length) throw Error('trailing provenance');
function site(needle, kind, after = 0) {
  const start = source.indexOf(needle, after);
  const found = records.filter(r => r.tag === 3 && r.kind === kind && r.path === 'main.sol'
    && r.start === start && r.end === start + needle.length);
  if (start < 0 || found.length !== 1) throw Error('site ' + needle + ' ' + start);
  return found[0];
}
const e = new WebAssembly.Instance(mod, {}).exports;
const f = e[exported.find(x => x.kind === 'function').name];
const code = e['sol.p42.failure_code.unstable'], rank = e['sol.p42.failure_site.unstable'];
let cases;
if (mode === 'entry') {
  const depth = site('launch(n - 1)', 1), sub = site('n - 1', 0);
  cases = [[7n,128n,0,0],[8n,0n,7,depth.rank],[-9223372036854775801n,0n,2,sub.rank],[3n,8n,0,0]];
  console.log(`entry depth=${depth.rank} arithmetic=${sub.rank}`);
} else {
  const leaf = site('leaf()', 1, source.indexOf('public function odd'));
  const mutual = site('even(n - 1, !value)', 1);
  cases = [[4n,40n,0,0],[5n,0n,7,leaf.rank],[6n,0n,7,mutual.rank],[3n,41n,0,0]];
  console.log(`mutual leaf=${leaf.rank} mutual=${mutual.rank}`);
}
for (const [input, value, c, s] of cases) {
  const result = f(input);
  console.log(`${input} ${result}/${code.value}/${rank.value}`);
  if (result !== value || code.value !== c || rank.value !== s) throw Error('packet');
}
if (process.argv[5] !== '-') {
  const wat = fs.readFileSync(process.argv[5], 'utf8');
  const matches = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
  const funcs = new Map(matches.map((m, i) => [m[1], wat.slice(m.index,
    i + 1 < matches.length ? matches[i + 1].index : wat.length).replace(/\s+/g, '')]));
  const wrapperId = wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1];
  const wrapper = funcs.get(wrapperId);
  if (!wrapper.includes('(global.set$global$0(i32.const0))')
      || !wrapper.includes('(global.set$global$1(i32.const0))')
      || !wrapper.includes('(i32.const1)')) throw Error('wrapper reset/depth');
  let guards = 0, calls = 0;
  for (const [id, body] of funcs) {
    if (id === wrapperId) continue;
    const gs = [...body.matchAll(/\(i32\.ge_u/g)];
    const cs = [...body.matchAll(/\(call\$\d+/g)];
    if (gs.length !== cs.length) throw Error('unguarded call in ' + id);
    for (let i = 0; i < gs.length; i++) {
      const before = body.slice(gs[i].index, cs[i].index);
      const after = body.slice(cs[i].index, i + 1 < gs.length ? gs[i+1].index : body.length);
      if (cs[i].index <= gs[i].index || !before.includes('(i32.const8)')
          || !before.includes('(global.set$global$0(i32.const7))')
          || !after.includes('(i32.add') || !after.includes('(global.get$global$0)'))
        throw Error('guard/call/pending route in ' + id);
    }
    guards += gs.length; calls += cs.length;
  }
  if (guards !== (mode === 'entry' ? 2 : 6)) throw Error('guard census ' + guards);
  console.log(`WAT ${mode} wrapper reset depth=1 bodies=${funcs.size-1} guarded calls=${calls}`);
}
]=])
    set(node_command $ENV{SOL_TEST_NODE_COMMAND})
    foreach(recursion IN ITEMS entry mutual)
        set(wat "-")
        if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
            set(wat "${TEST_DIR}/scalar_recursive_${recursion}.wat")
            execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}"
                "${TEST_DIR}/scalar_recursive_${recursion}.wasm" -o "${wat}"
                RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
            file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_dis.stdout" "${dis_out}")
            file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_dis.stderr" "${dis_err}")
            file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_dis.exit" "${dis_result}\n")
            if(NOT "${dis_result}" STREQUAL "0")
                message(FATAL_ERROR "recursive ${recursion} disassembly: ${dis_result} ${dis_err}")
            endif()
        endif()
        execute_process(COMMAND ${node_command} "${TEST_DIR}/scalar_recursive.js"
            "${TEST_DIR}/scalar_recursive_${recursion}.wasm"
            "${FIXTURE_DIR}/../emit_wasm_cli/scalar_recursive_${recursion}/main.sol" "${recursion}" "${wat}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_node.stdout" "${out}")
        file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_node.stderr" "${err}")
        file(WRITE "${TEST_DIR}/scalar_recursive_${recursion}_node.exit" "${result}\n")
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "recursive ${recursion} Node: ${result} ${out} ${err}")
        endif()
        message(STATUS "recursive ${recursion} Node:\n${out}")
    endforeach()
endif()

set(factorial "${FIXTURE_DIR}/../emit_wasm_cli/scalar_factorial")
file(READ "${factorial}/main.sol" factorial_source)
string(REGEX MATCHALL "function fact\\(" factorial_helper_matches "${factorial_source}")
list(LENGTH factorial_helper_matches factorial_helper_count)
if(NOT factorial_helper_count EQUAL 1)
    message(FATAL_ERROR "factorial helper declaration is not unique")
endif()
string(REPLACE "function fact(" "public function fact(" factorial_public_source "${factorial_source}")
string(REPLACE "public function fact(" "function fact(" factorial_restored_source "${factorial_public_source}")
if(NOT factorial_restored_source STREQUAL factorial_source)
    message(FATAL_ERROR "public helper source changed more than the helper modifier")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/scalar_factorial_public")
file(WRITE "${TEST_DIR}/scalar_factorial_public/main.sol" "${factorial_public_source}")
run_case(scalar_factorial_public 0 "${TEST_DIR}/scalar_factorial_public"
    -o "${TEST_DIR}/scalar_factorial_public.wasm")
run_case(scalar_factorial 0 "${factorial}" -o "${TEST_DIR}/scalar_factorial.wasm")
run_case(scalar_factorial_repeat 0 "${factorial}" -o "${TEST_DIR}/scalar_factorial_repeat.wasm")
run_case(scalar_factorial_metered 1 --max-steps=60 "${factorial}" -o "${TEST_DIR}/scalar_factorial_metered.wasm")
run_case(scalar_factorial_mutual 0 "${FIXTURE_DIR}/p44e_depth_mutual"
    -o "${TEST_DIR}/scalar_factorial_mutual.wasm")
if(EXISTS "${TEST_DIR}/scalar_factorial_metered.wasm")
    message(FATAL_ERROR "metered factorial unexpectedly published")
endif()
file(SHA256 "${TEST_DIR}/scalar_factorial.wasm" factorial_hash)
file(SHA256 "${TEST_DIR}/scalar_factorial_repeat.wasm" factorial_repeat_hash)
if(NOT factorial_hash STREQUAL factorial_repeat_hash)
    message(FATAL_ERROR "factorial output is not deterministic")
endif()
if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    set(factorial_wat "-")
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(factorial_wat "${TEST_DIR}/scalar_factorial.wat")
        execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/scalar_factorial.wasm"
            -o "${factorial_wat}" RESULT_VARIABLE factorial_dis_result
            OUTPUT_VARIABLE factorial_dis_out ERROR_VARIABLE factorial_dis_err)
        file(WRITE "${TEST_DIR}/scalar_factorial_dis.stdout" "${factorial_dis_out}")
        file(WRITE "${TEST_DIR}/scalar_factorial_dis.stderr" "${factorial_dis_err}")
        file(WRITE "${TEST_DIR}/scalar_factorial_dis.exit" "${factorial_dis_result}\n")
        if(NOT "${factorial_dis_result}" STREQUAL "0")
            message(FATAL_ERROR "factorial disassembly: ${factorial_dis_result} ${factorial_dis_err}")
        endif()
    endif()
    file(WRITE "${TEST_DIR}/scalar_factorial.js" [=[
const fs = require('fs');
const wasm = fs.readFileSync(process.argv[2]);
const source = fs.readFileSync(process.argv[3], 'utf8');
const m = new WebAssembly.Module(wasm);
const imports = WebAssembly.Module.imports(m), exported = WebAssembly.Module.exports(m);
if (imports.length || exported.length !== 3 || exported.filter(x => x.kind === 'function').length !== 1
    || exported.filter(x => x.kind === 'global').length !== 2) throw Error('unexpected ABI');
const sections = WebAssembly.Module.customSections(m, 'sol.p42.provenance.v1');
if (sections.length !== 1) throw Error('provenance section');
const b = Buffer.from(sections[0]); let p = 0;
const text = n => { const s = b.subarray(p, p + n).toString('utf8'); p += n; return s; };
const u32 = () => { const n = b.readUInt32LE(p); p += 4; return n; };
if (text(4) !== 'P42P' || u32() !== 1) throw Error('provenance header');
const count = u32(), records = [];
for (let i = 0; i < count; i++) {
  const tag = b[p++], kind = b[p++]; if (b[p++] || b[p++]) throw Error('reserved');
  const path = text(u32()), start = u32(), end = u32(), symbol = text(u32()), ordinal = u32();
  records.push({tag, kind, path, start, end, symbol, ordinal});
}
if (p !== b.length) throw Error('trailing provenance');
const find = (needle, kind) => {
  const start = source.indexOf(needle);
  const hits = records.map((r, i) => ({...r, rank: i + 1})).filter(r =>
    r.tag === 3 && r.path === 'main.sol' && r.start === start && r.end === start + needle.length
    && (kind === undefined || r.kind === kind));
  if (start < 0 || hits.length !== 1) throw Error('missing record ' + needle);
  return hits[0];
};
const depth = find('fact(n - 1)', 1), sub = find('n - 1', 0), entry = find('fact(n)', 1);
if (depth.symbol !== sub.symbol || depth.symbol === entry.symbol
    || new Set([depth.rank, sub.rank, entry.rank]).size !== 3 || depth.kind === sub.kind)
  throw Error('provenance owners or sites');
const e = new WebAssembly.Instance(m, {}).exports;
const f = e[exported.find(x => x.kind === 'function').name];
const code = e['sol.p42.failure_code.unstable'], site = e['sol.p42.failure_site.unstable'];
for (const [input, value, c, s] of [
  [3n, 6n, 0, 0], [6n, 720n, 0, 0], [7n, 0n, 7, depth.rank],
  [4n, 24n, 0, 0], [-9223372036854775802n, 0n, 2, sub.rank], [6n, 720n, 0, 0]]) {
  const result = f(input);
  console.log(`${input} ${result}/${code.value}/${site.value}`);
  if (result !== value || code.value !== c || site.value !== s) throw Error('packet mismatch');
}
console.log(`depth=${depth.rank} sub=${sub.rank} entry=${entry.rank} helper=${depth.symbol}`);
if (process.argv[4] !== '-') {
  const wat = fs.readFileSync(process.argv[4], 'utf8');
  const matches = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
  const funcs = new Map(matches.map((m, i) => [m[1], wat.slice(m.index,
    i + 1 < matches.length ? matches[i + 1].index : wat.length)]));
  const wrapperId = wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1];
  const wrapper = funcs.get(wrapperId).replace(/\s+/g, '');
  const callerId = wrapper.match(/\(call\$(\d+)/)[1];
  const caller = funcs.get(callerId).replace(/\s+/g, '');
  const helperId = caller.match(/\(call\$(\d+)/)[1];
  const helper = funcs.get(helperId).replace(/\s+/g, '');
  const subAt = helper.indexOf('(i64.sub'), guardAt = helper.indexOf('(i32.ge_u');
  const selfAt = helper.indexOf(`(call$${helperId}`, guardAt);
  const pendingAt = helper.indexOf('(if(i32.ne(global.get$global$0)(i32.const0))', selfAt);
  const mulAt = helper.indexOf('(i64.mul', pendingAt);
  if (helperId === callerId || subAt < 0 || !(subAt < guardAt && guardAt < selfAt
      && selfAt < pendingAt && pendingAt < mulAt)
      || !helper.slice(guardAt, selfAt).includes('(i32.const8)')
      || !helper.slice(guardAt, selfAt).includes('(i32.const7)')
      || !helper.slice(guardAt, selfAt).includes(`(i32.const${depth.rank})`)
      || !helper.slice(pendingAt, mulAt).includes('(return(i64.const0))')
      || !caller.includes('(i32.add')) throw Error('WAT recursion/failure route');
  console.log(`WAT caller=${callerId} helper=${helperId} checked-sub -> staged -> guard -> call -> pending -> multiply`);
}
]=])
    set(node_command $ENV{SOL_TEST_NODE_COMMAND})
    execute_process(COMMAND ${node_command} "${TEST_DIR}/scalar_factorial.js"
        "${TEST_DIR}/scalar_factorial.wasm" "${factorial}/main.sol" "${factorial_wat}"
        RESULT_VARIABLE factorial_node_result OUTPUT_VARIABLE factorial_node_output ERROR_VARIABLE factorial_node_error)
    file(WRITE "${TEST_DIR}/scalar_factorial_node.stdout" "${factorial_node_output}")
    file(WRITE "${TEST_DIR}/scalar_factorial_node.stderr" "${factorial_node_error}")
    file(WRITE "${TEST_DIR}/scalar_factorial_node.exit" "${factorial_node_result}\n")
    if(NOT "${factorial_node_result}" STREQUAL "0")
        message(FATAL_ERROR "factorial Node: ${factorial_node_result} ${factorial_node_output} ${factorial_node_error}")
    endif()
    message(STATUS "factorial Node:\n${factorial_node_output}")
endif()

file(MAKE_DIRECTORY "${TEST_DIR}/scalar_loop")
set(scalar_loop_source [=[module conformance.scalar_counted_loop

@entry
public function launch(count: Int64) -> Int64 effects { pure } {
    var current = 0
    while current < count decreases { count - current } {
        current += 1
    }
    return 42 / count
}
]=])
file(WRITE "${TEST_DIR}/scalar_loop/main.sol" "${scalar_loop_source}")
foreach(cap IN ITEMS 14 15 36 37 60)
    run_case("scalar_loop_${cap}" 0 "--max-steps=${cap}" "${TEST_DIR}/scalar_loop"
        -o "${TEST_DIR}/scalar_loop_${cap}.wasm")
endforeach()
run_case(scalar_loop_repeat 0 --max-steps=60 "${TEST_DIR}/scalar_loop"
    -o "${TEST_DIR}/scalar_loop_repeat.wasm")
run_case(scalar_loop_max 0 --max-steps=9223372036854775807 "${TEST_DIR}/scalar_loop"
    -o "${TEST_DIR}/scalar_loop_max.wasm")
run_case(scalar_loop_legacy 0 "${TEST_DIR}/scalar_loop" -o "${TEST_DIR}/scalar_loop_legacy.wasm")
file(SHA256 "${TEST_DIR}/scalar_loop_60.wasm" scalar_loop_hash)
file(SHA256 "${TEST_DIR}/scalar_loop_repeat.wasm" scalar_loop_repeat_hash)
if(NOT scalar_loop_hash STREQUAL scalar_loop_repeat_hash)
    message(FATAL_ERROR "metered loop is not deterministic")
endif()
set(bad_option_index 0)
foreach(option IN ITEMS "--max-steps=" "--max-steps=0" "--max-steps=-1"
        "--max-steps=+1" "--max-steps=1x" "--max-steps=9223372036854775808")
    math(EXPR bad_option_index "${bad_option_index} + 1")
    run_case("scalar_loop_bad_${bad_option_index}" 2 "${option}" "${TEST_DIR}/scalar_loop" -o "${TEST_DIR}/bad.wasm")
    if(EXISTS "${TEST_DIR}/bad.wasm")
        message(FATAL_ERROR "invalid step option published output: ${option}")
    endif()
endforeach()
run_case(scalar_loop_duplicate 2 --max-steps=1 --max-steps=2 "${TEST_DIR}/scalar_loop"
    -o "${TEST_DIR}/bad.wasm")
run_case(scalar_loop_mixed1 2 --represented --max-steps=1 "${TEST_DIR}/scalar_loop"
    -o "${TEST_DIR}/bad.wasm")
run_case(scalar_loop_mixed2 2 --max-steps=1 --represented "${TEST_DIR}/scalar_loop"
    -o "${TEST_DIR}/bad.wasm")
run_case(scalar_loop_outside 1 --max-steps=1 "${TEST_DIR}/scalar" -o "${TEST_DIR}/bad.wasm")
if(EXISTS "${TEST_DIR}/bad.wasm" OR NOT scalar_loop_outside_error MATCHES "unsupported scalar Wasm closure")
    message(FATAL_ERROR "out-of-profile metering must reject without output")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/scalar_two_loops" "${TEST_DIR}/scalar_loop_helper"
    "${TEST_DIR}/scalar_loop_contract")
string(REPLACE "    return 42 / count"
    "    while current < count decreases { count - current } { current += 1 }\n    return 42 / count"
    two_loops_source "${scalar_loop_source}")
string(REPLACE "@entry" "function helper(value: Int64) -> Int64 effects { pure } { return value }\n\n@entry"
    helper_loop_source "${scalar_loop_source}")
string(REPLACE "return 42 / count" "return helper(42 / count)"
    helper_loop_source "${helper_loop_source}")
string(REPLACE "effects { pure } {" "effects { pure } requires { count >= 0 } {"
    contract_loop_source "${scalar_loop_source}")
file(WRITE "${TEST_DIR}/scalar_two_loops/main.sol" "${two_loops_source}")
file(WRITE "${TEST_DIR}/scalar_loop_helper/main.sol" "${helper_loop_source}")
file(WRITE "${TEST_DIR}/scalar_loop_contract/main.sol" "${contract_loop_source}")
foreach(shape IN ITEMS scalar_two_loops scalar_loop_helper scalar_loop_contract)
    run_case("${shape}_rejected" 1 --max-steps=60 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
    if(EXISTS "${TEST_DIR}/${shape}.wasm")
        message(FATAL_ERROR "${shape} unexpectedly published")
    endif()
endforeach()
if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    file(WRITE "${TEST_DIR}/scalar_loop.js" [=[
const fs = require('fs');
const path = require('path');
const dir = process.argv[2];
const load = n => new WebAssembly.Module(fs.readFileSync(path.join(dir, `scalar_loop_${n}.wasm`)));
const shape = m => [WebAssembly.Module.imports(m), WebAssembly.Module.exports(m)];
const legacy = load('legacy');
for (const cap of [14, 15, 36, 37, 60]) {
  const m = load(cap);
  if (JSON.stringify(shape(m)) !== JSON.stringify(shape(legacy))) throw Error('ABI changed');
  const e = new WebAssembly.Instance(m, {}).exports;
  const f = e[Object.keys(e).find(k => k.startsWith('sol.e1.'))];
  const check = (arg, value, code, site) => {
    const actual = [f(BigInt(arg)), e['sol.p42.failure_code.unstable'].value,
                    e['sol.p42.failure_site.unstable'].value];
    console.log(cap, arg, ...actual.map(String));
    if (actual[0] !== BigInt(value) || actual[1] !== code || actual[2] !== site)
      throw Error(`packet mismatch: ${actual}`);
  };
  if (cap === 14) check(0, 0, 6, 36);
  if (cap === 15) check(0, 0, 3, 35);
  if (cap === 36) check(1, 0, 6, 33);
  if (cap === 37) check(1, 42, 0, 0);
  if (cap === 60) { check(1, 42, 0, 0); check(1000, 0, 6, 23); check(1, 42, 0, 0); }
}
]=])
    execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/scalar_loop.js" "${TEST_DIR}"
        RESULT_VARIABLE sl_node_result OUTPUT_VARIABLE sl_node_out ERROR_VARIABLE sl_node_err)
    file(WRITE "${TEST_DIR}/scalar_loop_node.stdout" "${sl_node_out}")
    file(WRITE "${TEST_DIR}/scalar_loop_node.stderr" "${sl_node_err}")
    file(WRITE "${TEST_DIR}/scalar_loop_node.exit" "${sl_node_result}\n")
    if(NOT "${sl_node_result}" STREQUAL "0")
        message(FATAL_ERROR "scalar loop Node: ${sl_node_result} ${sl_node_out} ${sl_node_err}")
    endif()
    message(STATUS "scalar loop Node:\n${sl_node_out}")
endif()
if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/scalar_loop_60.wasm"
        -o "${TEST_DIR}/scalar_loop_60.wat" RESULT_VARIABLE sl_dis_result ERROR_VARIABLE sl_dis_error)
    if(NOT "${sl_dis_result}" STREQUAL "0")
        message(FATAL_ERROR "scalar loop wasm-dis: ${sl_dis_error}")
    endif()
endif()

file(MAKE_DIRECTORY "${TEST_DIR}/unit_price_helper_panic")
set(helper_panic_source [=[module example.unit_price_helper_panic

function unit_price(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "units must be positive" }
    return total / units
}

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    return unit_price(total, units)
}
]=])
file(WRITE "${TEST_DIR}/unit_price_helper_panic/main.sol" "${helper_panic_source}")
run_case(unit_price_helper_panic 0 "${TEST_DIR}/unit_price_helper_panic"
    -o "${TEST_DIR}/unit_price_helper_panic.wasm")
run_case(unit_price_helper_panic_repeat 0 "${TEST_DIR}/unit_price_helper_panic"
    -o "${TEST_DIR}/unit_price_helper_panic_repeat.wasm")
file(SHA256 "${TEST_DIR}/unit_price_helper_panic/main.sol" helper_source_sha)
file(SHA256 "${TEST_DIR}/unit_price_helper_panic.wasm" helper_wasm_sha)
file(SHA256 "${TEST_DIR}/unit_price_helper_panic_repeat.wasm" helper_repeat_sha)
if(NOT helper_source_sha STREQUAL "3fb1558450bea50b710eefca22360314954120ca2ec035bbf413cfc232e16c7c"
    OR NOT helper_wasm_sha STREQUAL "fa5d9580a135a677c7cb310d4deb355caaa4bf34117783f23ffb3347f3926ec9"
    OR NOT helper_wasm_sha STREQUAL helper_repeat_sha)
    message(FATAL_ERROR "helper panic artifact digest mismatch: ${helper_source_sha} ${helper_wasm_sha} ${helper_repeat_sha}")
endif()
string(REPLACE "unit_price(total, units)" "unit_price(units, total)" helper_swapped "${helper_panic_source}")
string(REPLACE "    return unit_price(total, units)"
    "    if units > 0 { return unit_price(total, units) } else { return 0 }"
    helper_branch "${helper_panic_source}")
string(REPLACE "-> Int64 effects { panic } {\n    return unit_price"
    "-> Int64 effects { panic } requires { total >= 0 } {\n    return unit_price"
    helper_contract "${helper_panic_source}")
string(REPLACE "@entry\n" "function relay(total: Int64, units: Int64) -> Int64 effects { panic } { return unit_price(total, units) }\n\n@entry\n"
    helper_hop "${helper_panic_source}")
string(REPLACE "    return unit_price(total, units)\n}\n" "    return relay(total, units)\n}\n"
    helper_hop "${helper_hop}")
string(REPEAT "a" 190 helper_a190)
string(REPLACE "units must be positive" "${helper_a190}é" helper_192 "${helper_panic_source}")
foreach(shape IN ITEMS helper_swapped helper_branch helper_hop)
    file(MAKE_DIRECTORY "${TEST_DIR}/${shape}")
    file(WRITE "${TEST_DIR}/${shape}/main.sol" "${${shape}}")
    run_case(${shape} 0 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
endforeach()
foreach(shape IN ITEMS helper_contract helper_192)
    file(MAKE_DIRECTORY "${TEST_DIR}/${shape}")
    file(WRITE "${TEST_DIR}/${shape}/main.sol" "${${shape}}")
    run_case(${shape} 1 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
    if(NOT ${shape}_error MATCHES "unsupported scalar Wasm closure" OR EXISTS "${TEST_DIR}/${shape}.wasm")
        message(FATAL_ERROR "${shape}: not a scalar rejection: ${${shape}_error}")
    endif()
    message(STATUS "I ${shape}: scalar rejection")
endforeach()

run_case(price 0 "${TEST_DIR}/price" -o "${TEST_DIR}/price.wasm")
run_case(shared_invoice 0 "${FIXTURE_DIR}/../run_cli/scalar_invoice" -o "${TEST_DIR}/shared_invoice.wasm")
file(MAKE_DIRECTORY "${TEST_DIR}/checked_price" "${TEST_DIR}/unsupported_price"
    "${TEST_DIR}/withdrawal" "${TEST_DIR}/reversed_withdrawal" "${TEST_DIR}/duplicate_formal"
    "${TEST_DIR}/duration" "${TEST_DIR}/strict_literal"
    "${TEST_DIR}/strict_duplicate" "${TEST_DIR}/strict_computed"
    "${TEST_DIR}/and_withdrawal" "${TEST_DIR}/and_or"
    "${TEST_DIR}/and_nested" "${TEST_DIR}/and_computed" "${TEST_DIR}/discount"
    "${TEST_DIR}/or_computed" "${TEST_DIR}/or_lookalike"
    "${TEST_DIR}/invoice" "${TEST_DIR}/ensure_gt" "${TEST_DIR}/mixed_contracts"
    "${TEST_DIR}/mixed_compound" "${TEST_DIR}/helper_invoice" "${TEST_DIR}/two_helpers"
    "${TEST_DIR}/paired_or" "${TEST_DIR}/paired_nested" "${TEST_DIR}/paired_computed"
    "${TEST_DIR}/paired_if" "${TEST_DIR}/paired_gt" "${TEST_DIR}/paired_helper"
    "${TEST_DIR}/account_credit" "${TEST_DIR}/computed_old"
    "${TEST_DIR}/requires_old" "${TEST_DIR}/requires_old_other" "${TEST_DIR}/requires_old_compound"
    "${TEST_DIR}/requires_old_computed" "${TEST_DIR}/requires_old_multiple" "${TEST_DIR}/requires_old_helper"
    "${TEST_DIR}/unit_price_guard" "${TEST_DIR}/unguarded_unreachable"
    "${TEST_DIR}/guard_if_lookalike" "${TEST_DIR}/two_statement_guards"
    "${TEST_DIR}/minimum_order" "${TEST_DIR}/minimum_order_or"
    "${TEST_DIR}/minimum_order_two_calls" "${TEST_DIR}/minimum_order_helper_contract")
set(minimum_order [=[module example.minimum_order

function calculate_total(price: Int64, units: Int64) -> Int64 effects { pure } {
    return price * units
}

@entry
public function launch(price: Int64, units: Int64) -> Int64 effects { pure }
    requires { price >= 0 && units > 0 }
    ensures { result >= 100 } {
    return calculate_total(price, units)
}
]=])
file(WRITE "${TEST_DIR}/minimum_order/main.sol" "${minimum_order}")
string(REPLACE "price >= 0 && units > 0" "price >= 0 || units > 0" negative "${minimum_order}")
file(WRITE "${TEST_DIR}/minimum_order_or/main.sol" "${negative}")
string(REPLACE "return calculate_total(price, units)" "let first = calculate_total(price, units)\n    return calculate_total(first, units)" negative "${minimum_order}")
file(WRITE "${TEST_DIR}/minimum_order_two_calls/main.sol" "${negative}")
string(REPLACE "effects { pure } {\n    return price * units" "effects { pure } requires { price >= 0 } {\n    return price * units" negative "${minimum_order}")
file(WRITE "${TEST_DIR}/minimum_order_helper_contract/main.sol" "${negative}")
file(SHA256 "${TEST_DIR}/minimum_order/main.sol" minimum_order_source_sha)
if(NOT minimum_order_source_sha STREQUAL "9cbc7c49332e9b2a9b54279d49d619a2b20f1718e9c957806f9469a1aab75538")
    message(FATAL_ERROR "minimum order source digest mismatch: ${minimum_order_source_sha}")
endif()
file(WRITE "${TEST_DIR}/checked_price/main.sol"
    "module example.checked_price\n@entry\npublic function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } requires { quantity >= 0 } { return price * quantity }\n")
file(WRITE "${TEST_DIR}/unsupported_price/main.sol"
    "module example.unsupported_price\n@entry\npublic function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } requires { quantity + 1 >= 0 } { return price * quantity }\n")
file(WRITE "${TEST_DIR}/withdrawal/main.sol"
    "module example.withdrawal\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { balance >= withdrawal } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/reversed_withdrawal/main.sol"
    "module example.reversed_withdrawal\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal >= balance } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/duplicate_formal/main.sol"
    "module example.duplicate_formal\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { balance >= balance } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/duration/main.sol"
    "module example.duration\n@entry\npublic function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > start } { return end - start }\n")
file(WRITE "${TEST_DIR}/strict_literal/main.sol"
    "module example.strict_literal\n@entry\npublic function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > 5 } { return end - start }\n")
file(WRITE "${TEST_DIR}/strict_duplicate/main.sol"
    "module example.strict_duplicate\n@entry\npublic function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > end } { return end - start }\n")
file(WRITE "${TEST_DIR}/strict_computed/main.sol"
    "module example.strict_computed\n@entry\npublic function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end + 1 > start } { return end - start }\n")
file(WRITE "${TEST_DIR}/and_withdrawal/main.sol"
    "module example.and_withdrawal\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 && balance >= withdrawal } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/and_or/main.sol"
    "module example.and_or\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 || balance >= withdrawal || balance > 0 } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/and_nested/main.sol"
    "module example.and_nested\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 && balance >= withdrawal && balance > 0 } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/and_computed/main.sol"
    "module example.and_computed\n@entry\npublic function launch(balance: Int64, withdrawal: Int64) -> Int64 effects { pure } requires { withdrawal > 0 && balance + 1 >= withdrawal } { return balance - withdrawal }\n")
file(WRITE "${TEST_DIR}/discount/main.sol"
    "module example.discount\n@entry\npublic function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { subtotal >= 10000 || loyalty >= 12 } { return subtotal - subtotal / 10 }\n")
file(WRITE "${TEST_DIR}/or_computed/main.sol"
    "module example.or_computed\n@entry\npublic function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { subtotal >= 10000 || loyalty + 1 >= 12 } { return subtotal }\n")
file(WRITE "${TEST_DIR}/or_lookalike/main.sol"
    "module example.or_lookalike\n@entry\npublic function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { if subtotal >= 10000 { true } else { loyalty >= 12 } } { return subtotal }\n")
file(WRITE "${TEST_DIR}/invoice/main.sol"
    "module example.invoice\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } ensures { result >= 0 } { return subtotal - discount }\n")
file(WRITE "${TEST_DIR}/ensure_gt/main.sol"
    "module example.ensure_gt\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } ensures { result > 0 } { return subtotal - discount }\n")
file(WRITE "${TEST_DIR}/mixed_contracts/main.sol"
    "module example.mixed_contracts\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 } ensures { result >= 0 } { return subtotal - discount }\n")
file(WRITE "${TEST_DIR}/mixed_compound/main.sol"
    "module example.mixed_compound\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 && discount >= 0 } ensures { result >= 0 } { return subtotal - discount }\n")
foreach(shape IN ITEMS paired_or paired_nested paired_computed paired_if paired_gt paired_helper)
    set(pre "subtotal >= 0 && discount >= 0")
    set(post "result >= 0")
    set(helper "")
    set(body "subtotal - discount")
    if(shape STREQUAL "paired_or")
        set(pre "subtotal >= 0 || discount >= 0")
    elseif(shape STREQUAL "paired_nested")
        set(pre "subtotal >= 0 && discount >= 0 && subtotal > 0")
    elseif(shape STREQUAL "paired_computed")
        set(pre "subtotal >= 0 && discount + 1 >= 0")
    elseif(shape STREQUAL "paired_if")
        set(pre "if subtotal >= 0 { discount >= 0 } else { false }")
    elseif(shape STREQUAL "paired_gt")
        set(post "result > 0")
    else()
        set(helper "function calculate(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }\n")
        set(body "calculate(subtotal, discount)")
    endif()
    file(WRITE "${TEST_DIR}/${shape}/main.sol"
        "module example.${shape}\n${helper}@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { ${pre} } ensures { ${post} } { return ${body} }\n")
endforeach()
file(WRITE "${TEST_DIR}/helper_invoice/main.sol"
    "module example.helper_invoice\nfunction calculate_total(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 } ensures { result >= 0 } { return calculate_total(subtotal, discount) }\n")
file(WRITE "${TEST_DIR}/two_helpers/main.sol"
    "module example.two_helpers\nfunction calculate_total(subtotal: Int64, discount: Int64) -> Int64 effects { pure } { return subtotal - discount }\n@entry\npublic function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure } requires { subtotal >= 0 } ensures { result >= 0 } { let starting = calculate_total(subtotal, 0) return calculate_total(starting, discount) }\n")
file(WRITE "${TEST_DIR}/account_credit/main.sol"
    "module example.account_credit\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } ensures { result >= old(balance) } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/computed_old/main.sol"
    "module example.computed_old\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } ensures { result >= old(balance) + 1 } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old/main.sol"
    "module example.account_credit\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old_other/main.sol"
    "module example.requires_old_other\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { credit >= 0 } ensures { result >= old(balance) } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old_compound/main.sol"
    "module example.requires_old_compound\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 && credit >= 0 } ensures { result >= old(balance) } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old_computed/main.sol"
    "module example.requires_old_computed\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) + 1 } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old_multiple/main.sol"
    "module example.requires_old_multiple\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) + old(credit) } { return balance + credit }\n")
file(WRITE "${TEST_DIR}/requires_old_helper/main.sol"
    "module example.requires_old_helper\nfunction add(balance: Int64, credit: Int64) -> Int64 effects { pure } { return balance + credit }\n@entry\npublic function launch(balance: Int64, credit: Int64) -> Int64 effects { pure } requires { balance >= 0 } ensures { result >= old(balance) } { return add(balance, credit) }\n")
file(WRITE "${TEST_DIR}/unit_price_guard/main.sol"
    "module example.unit_price_guard\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { require units > 0 else { unreachable because { true } } return total / units }\n")
foreach(shape IN ITEMS unit_price_panic panic_empty panic_escaped panic_191 panic_192 panic_bare panic_binding)
    file(MAKE_DIRECTORY "${TEST_DIR}/${shape}")
endforeach()
set(panic_source [=[module example.unit_price_panic

@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else { panic "units must be positive" }
    return total / units
}
]=])
file(WRITE "${TEST_DIR}/unit_price_panic/main.sol" "${panic_source}")
file(SHA256 "${TEST_DIR}/unit_price_panic/main.sol" panic_source_sha)
if(NOT panic_source_sha STREQUAL "2bbf0fac79dcfafbc71645bdb249dc1b468dab98eaa00aafee83657b235f3bc5")
    message(FATAL_ERROR "panic source digest mismatch: ${panic_source_sha}")
endif()
string(REPLACE "\"units must be positive\"" "\"\"" panic_empty "${panic_source}")
string(REPLACE "\"units must be positive\"" [=["\n\t\"\\"]=] panic_escaped "${panic_source}")
string(REPEAT "a" 189 a189)
string(REPEAT "a" 190 a190)
string(REPLACE "units must be positive" "${a189}é" panic_191 "${panic_source}")
string(REPLACE "units must be positive" "${a190}é" panic_192 "${panic_source}")
string(REPLACE "require units > 0 else { panic \"units must be positive\" }"
    "panic \"units must be positive\"" panic_bare "${panic_source}")
string(REPLACE "panic \"units must be positive\""
    "let message = \"units must be positive\" panic message" panic_binding "${panic_source}")
foreach(shape IN ITEMS panic_empty panic_escaped panic_191 panic_192 panic_bare panic_binding)
    file(WRITE "${TEST_DIR}/${shape}/main.sol" "${${shape}}")
endforeach()
foreach(shape IN ITEMS unit_price_panic panic_empty panic_escaped panic_191 panic_bare)
    run_case(${shape} 0 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
endforeach()
foreach(shape IN ITEMS panic_192 panic_binding)
    run_case(${shape} 1 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
    if(EXISTS "${TEST_DIR}/${shape}.wasm" OR NOT ${shape}_error MATCHES "unsupported scalar Wasm closure")
        message(FATAL_ERROR "${shape}: expected scalar rejection: ${${shape}_error}")
    endif()
endforeach()
run_case(panic_repeat 0 "${TEST_DIR}/unit_price_panic" -o "${TEST_DIR}/unit_price_panic_repeat.wasm")
file(SHA256 "${TEST_DIR}/unit_price_panic.wasm" panic_sha)
file(SHA256 "${TEST_DIR}/unit_price_panic_repeat.wasm" panic_repeat_sha)
if(NOT panic_sha STREQUAL "a3355e68d306793851700337aa5894afc377227f8ef6e9046f1c45298813cd75"
    OR NOT panic_sha STREQUAL panic_repeat_sha)
    message(FATAL_ERROR "panic C/CLI/repeat Wasm digest mismatch: ${panic_sha} ${panic_repeat_sha}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files
    "${TEST_DIR}/unit_price_panic.wasm" "${TEST_DIR}/unit_price_panic_repeat.wasm"
    RESULT_VARIABLE panic_compare_result)
if(NOT "${panic_compare_result}" STREQUAL "0")
    message(FATAL_ERROR "panic repeat bytes differ: ${panic_compare_result}")
endif()

set(scalar_panic_cfg "${CMAKE_CURRENT_LIST_DIR}/scalar_panic_cfg")
set(scalar_panic_chain "${CMAKE_CURRENT_LIST_DIR}/scalar_panic_chain")
set(scalar_panic_nullary "${FIXTURE_DIR}/p42_scalar_panic")
foreach(case IN ITEMS cfg chain nullary)
    set(package "${scalar_panic_${case}}")
    set(wasm "${TEST_DIR}/scalar_panic_${case}.wasm")
    run_case(scalar_panic_${case} 0 "${package}" -o "${wasm}")
    run_case(scalar_panic_${case}_repeat 0 "${package}" -o "${wasm}.repeat")
    file(SHA256 "${wasm}" first)
    file(SHA256 "${wasm}.repeat" repeat)
    if(NOT first STREQUAL repeat)
        message(FATAL_ERROR "scalar panic ${case} is nondeterministic")
    endif()
endforeach()
file(MAKE_DIRECTORY "${TEST_DIR}/panic_recursive")
file(WRITE "${TEST_DIR}/panic_recursive/main.sol" [=[
module example.panic_recursive

@entry
public function launch(n: Int64) -> Int64 effects { panic } {
    if n <= 0 { panic "bottom" } else { return launch(n - 1) }
}
]=])
run_case(panic_recursive 1 "${TEST_DIR}/panic_recursive" -o "${TEST_DIR}/panic_recursive.wasm")
if(EXISTS "${TEST_DIR}/panic_recursive.wasm"
    OR NOT panic_recursive_error MATCHES "unsupported scalar Wasm closure")
    message(FATAL_ERROR "recursive literal-panic profile was not rejected: ${panic_recursive_error}")
endif()
run_case(scalar_panic_metered 1 --max-steps=100 "${scalar_panic_cfg}" -o "${TEST_DIR}/scalar_panic_metered.wasm")
if(EXISTS "${TEST_DIR}/scalar_panic_metered.wasm"
    OR NOT scalar_panic_metered_error MATCHES "unsupported scalar Wasm closure")
    message(FATAL_ERROR "metered literal-panic profile produced an artifact")
endif()
run_case(scalar_panic_no_clobber 1 "${scalar_panic_cfg}" -o "${TEST_DIR}/scalar_panic_cfg.wasm")
file(SHA256 "${TEST_DIR}/scalar_panic_cfg.wasm" cfg_after_no_clobber)
file(SHA256 "${TEST_DIR}/scalar_panic_cfg.wasm.repeat" cfg_expected)
if(NOT cfg_after_no_clobber STREQUAL cfg_expected
    OR NOT scalar_panic_no_clobber_error MATCHES "output already exists")
    message(FATAL_ERROR "scalar panic no-clobber changed the output")
endif()

if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    file(WRITE "${TEST_DIR}/scalar_panic.js" [=[
const fs = require('fs'), assert = require('assert');
const [name, path, source, watPath] = process.argv.slice(2);
const module_ = new WebAssembly.Module(fs.readFileSync(path));
assert.deepStrictEqual(WebAssembly.Module.imports(module_), []);
const entry = WebAssembly.Module.exports(module_).filter(x => x.kind === 'function');
assert.strictEqual(entry.length, 1);
assert.strictEqual(WebAssembly.Module.exports(module_).length, 6);
const e = new WebAssembly.Instance(module_).exports, run = e[entry[0].name];
const code = e['sol.p42.failure_code.unstable'], site = e['sol.p42.failure_site.unstable'];
const len = e['sol.p44.panic_detail_length.unstable'], off = e['sol.p44.panic_detail_offset.unstable'];
const data = new Uint8Array(e['sol.memory.v1'].buffer);
const expected = {
    cfg: [[[3n], 0n, 1, 'too many', 'panic "too many"'], [[-1n], 0n, 1, '', 'panic ""'],
        [[2n], 2n, 0, '', '']],
    chain: [[[-1n], 0n, 1, 'leaf\n', 'panic "leaf\\n"'],
        [[9223372036854775807n], 0n, 2, '', 'value + 1'], [[1n], 10n, 0, '', '']],
    nullary: [[[], 0n, 1, 'not supported by P4.2', 'panic "not supported by P4.2"'],
        [[], 0n, 1, 'not supported by P4.2', 'panic "not supported by P4.2"']],
}[name];
assert.strictEqual(run.length, expected[0][0].length);
assert.strictEqual(data.length, 65536);
assert.strictEqual(off.value, 9 + Math.max(...expected.map(row => Buffer.byteLength(row[3]))));
assert.deepStrictEqual([code.value, site.value, len.value, data[off.value]], [0, 0, 0, 0]);

const sections = WebAssembly.Module.customSections(module_, 'sol.p42.provenance.v1');
assert.strictEqual(sections.length, 1);
const section = Buffer.from(sections[0]), input = fs.readFileSync(source);
let pos = 4;
function u32() { const n = section.readUInt32LE(pos); pos += 4; return n; }
function string() {
    const size = u32(), s = section.toString('utf8', pos, pos + size);
    pos += size; return s;
}
assert.strictEqual(section.toString('ascii', 0, 4), 'P42P');
assert.strictEqual(u32(), 1);
const records = [null], count = u32();
for (let i = 0; i < count; ++i) {
    const tag = section[pos], kind = section[pos + 1]; pos += 4;
    records.push({tag, kind, file: string(), start: u32(), end: u32(), owner: string(), ordinal: u32()});
}
assert.strictEqual(pos, section.length);
const sites = [];
for (const [args, value, failure, text, span] of expected) {
    const detail = Buffer.from(text);
    assert.strictEqual(run(...args), value);
    assert.strictEqual(code.value, failure);
    assert.strictEqual(len.value, detail.length);
    assert.deepStrictEqual(Buffer.from(data.slice(off.value, off.value + len.value + 1)),
        Buffer.concat([detail, Buffer.alloc(1)]));
    const row = records[site.value];
    if (failure) {
        assert.ok(row && row.tag === 3 && row.kind === (failure === 1 ? 2 : 0));
        assert.strictEqual(row.file, 'main.sol');
        assert.strictEqual(input.indexOf(span), row.start);
        assert.strictEqual(input.toString('utf8', row.start, row.end), span);
        assert.ok(row.owner.startsWith('sol.i1.'));
    } else assert.strictEqual(site.value, 0);
    sites.push(site.value);
    console.log(`${name}(${args}) -> ${value}/${code.value}/${site.value}/${len.value} bytes=${detail.toString('hex')} span=${row ? `${row.file}:${row.start}..${row.end}` : '-'}`);
}
if (name === 'cfg') assert.notStrictEqual(sites[0], sites[1]);
if (name === 'nullary') assert.strictEqual(sites[0], sites[1]);

if (watPath !== '-') {
    const wat = fs.readFileSync(watPath, 'utf8');
    assert.ok(wat.includes('(memory $0 1 1)') && !wat.includes('(data ') && !wat.includes('.load'));
    const ids = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
    const funcs = new Map(ids.map((m,i) => [m[1], wat.slice(m.index,
        i + 1 < ids.length ? ids[i+1].index : wat.length)]));
    const compact = s => s.replace(/\s+/g, '');
    const wrapper = compact(funcs.get(wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1]));
    const callTarget = s => s.match(/\(call\$(\d+)/)[1];
    let at = -1;
    for (const op of ['(global.set$global$0(i32.const0))', '(global.set$global$1(i32.const0))',
        '(global.set$global$3(i32.const0))', `(i32.store8(i32.const${off.value})(i32.const0))`, '(call$']) {
        const next = wrapper.indexOf(op);
        assert.ok(next > at, op); at = next;
    }
    if (name === 'chain') {
        let target = callTarget(wrapper);
        for (const operation of ['(i64.mul', '(i64.add']) {
            const caller = funcs.get(target), calls = compact(caller).match(/\(call\$\d+/g);
            assert.strictEqual(calls.length, 1);
            const blocks = new Map();
            let pc;
            for (const part of caller.split('   (if\n    (i32.eq\n').slice(1)) {
                const h = part.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
                assert.ok(h); pc = h[1]; blocks.set(h[2], compact(part));
            }
            const invoke = [...blocks.values()].find(x => x.includes(calls[0]));
            const route = invoke.match(/\(if\(i32.ne\(global.get\$global\$0\)\(i32.const0\)\)\(then(.*?)\)\(else(.*?)\)\)\(unreachable\)/);
            assert.ok(route && invoke.indexOf(calls[0]) < route.index);
            const jump = new RegExp(`\\(local.set\\$${pc}\\(i32.const(\\d+)\\)\\)\\(br\\$label\\)`);
            assert.strictEqual(route[1], route[1].match(jump)[0]);
            const pending = blocks.get(route[1].match(jump)[1]), normal = blocks.get(route[2].match(jump)[1]);
            assert.match(pending, /\(local.set\$\d+\(i32.const0\)\).*\(return\(i64.const0\)\)/);
            assert.ok(!pending.includes('(global.set') && !pending.includes(operation));
            assert.ok(route[2].includes('(local.get$') && normal.includes(operation));
            assert.ok(!caller.includes('.store') && !compact(caller).includes('(global.set$global$3'));
            console.log(`WAT caller=${target} pending=${route[1].match(jump)[1]} cleans and returns sentinel; normal=${route[2].match(jump)[1]} computes ${operation.slice(1)}`);
            target = callTarget(invoke);
        }
        const leaf = compact(funcs.get(target));
        assert.ok(leaf.includes('(global.set$global$3(i32.const5))'));
        assert.ok(leaf.includes(`(global.set$global$1(i32.const${sites[0]}))`));
    } else if (name === 'cfg') {
        const body = compact(funcs.get(callTarget(wrapper)));
        for (const s of sites.slice(0, 2))
            assert.ok(body.includes(`(global.set$global$1(i32.const${s}))`));
        assert.ok(body.includes(`(i64.storealign=1(i32.const${off.value})(i64.const8750038247350955892))`));
    }
    console.log(`WAT ${name} wrapper clears packet before entry; bounded constant stores, no template`);
}
]=])
    foreach(case IN ITEMS cfg chain nullary)
        set(wasm "${TEST_DIR}/scalar_panic_${case}.wasm")
        set(wat "-")
        if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
            set(wat "${TEST_DIR}/scalar_panic_${case}.wat")
            string(JOIN "\n" dis "$ENV{SOL_TEST_WASM_DIS}" "${wasm}" -o "${wat}")
            file(WRITE "${TEST_DIR}/scalar_panic_${case}_dis.command" "${dis}\n")
            execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${wasm}" -o "${wat}"
                RESULT_VARIABLE result OUTPUT_FILE "${TEST_DIR}/scalar_panic_${case}_dis.stdout"
                ERROR_FILE "${TEST_DIR}/scalar_panic_${case}_dis.stderr")
            file(WRITE "${TEST_DIR}/scalar_panic_${case}_dis.exit" "${result}\n")
            if(NOT result STREQUAL "0")
                message(FATAL_ERROR "scalar panic ${case} disassembly failed: ${result}")
            endif()
        endif()
        set(args "${TEST_DIR}/scalar_panic.js" "${case}" "${wasm}" "${scalar_panic_${case}}/main.sol" "${wat}")
        string(JOIN "\n" command $ENV{SOL_TEST_NODE_COMMAND} ${args})
        file(WRITE "${TEST_DIR}/scalar_panic_${case}_node.command" "${command}\n")
        execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} ${args}
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        file(WRITE "${TEST_DIR}/scalar_panic_${case}_node.stdout" "${out}")
        file(WRITE "${TEST_DIR}/scalar_panic_${case}_node.stderr" "${err}")
        file(WRITE "${TEST_DIR}/scalar_panic_${case}_node.exit" "${result}\n")
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "scalar panic ${case} Node/WAT failed: ${result} ${out} ${err}")
        endif()
        message(STATUS "${out}")
    endforeach()
endif()

file(WRITE "${TEST_DIR}/unguarded_unreachable/main.sol"
    "module example.unguarded_unreachable\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { unreachable because { true } }\n")
file(WRITE "${TEST_DIR}/guard_if_lookalike/main.sol"
    "module example.guard_if_lookalike\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { if units > 0 { return total / units } else { unreachable because { true } } }\n")
file(WRITE "${TEST_DIR}/two_statement_guards/main.sol"
    "module example.two_statement_guards\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { pure } { require total > 0 else { unreachable because { true } } require units > 0 else { unreachable because { true } } return total / units }\n")
run_case(checked_price 0 "${TEST_DIR}/checked_price" -o "${TEST_DIR}/checked_price.wasm")
run_case(withdrawal 0 "${TEST_DIR}/withdrawal" -o "${TEST_DIR}/withdrawal.wasm")
run_case(reversed_withdrawal 0 "${TEST_DIR}/reversed_withdrawal" -o "${TEST_DIR}/reversed_withdrawal.wasm")
run_case(duration 0 "${TEST_DIR}/duration" -o "${TEST_DIR}/duration.wasm")
run_case(strict_literal 0 "${TEST_DIR}/strict_literal" -o "${TEST_DIR}/strict_literal.wasm")
run_case(and_withdrawal 0 "${TEST_DIR}/and_withdrawal" -o "${TEST_DIR}/and_withdrawal.wasm")
run_case(discount 0 "${TEST_DIR}/discount" -o "${TEST_DIR}/discount.wasm")
run_case(invoice 0 "${TEST_DIR}/invoice" -o "${TEST_DIR}/invoice.wasm")
run_case(mixed_contracts 0 "${TEST_DIR}/mixed_contracts" -o "${TEST_DIR}/mixed_contracts.wasm")
run_case(mixed_compound 0 "${TEST_DIR}/mixed_compound" -o "${TEST_DIR}/mixed_compound.wasm")
run_case(minimum_order 0 "${TEST_DIR}/minimum_order" -o "${TEST_DIR}/minimum_order.wasm")
foreach(case IN ITEMS minimum_order mixed_compound)
    run_case(${case}_repeat 0 "${TEST_DIR}/${case}" -o "${TEST_DIR}/${case}_repeat.wasm")
    file(SHA256 "${TEST_DIR}/${case}.wasm" first)
    file(SHA256 "${TEST_DIR}/${case}_repeat.wasm" repeat)
    if(NOT first STREQUAL repeat)
        message(FATAL_ERROR "${case} Wasm repeat digest mismatch")
    endif()
    message(STATUS "${case} Wasm sha256=${first}")
endforeach()
foreach(case IN ITEMS success pre_left pre_right post overflow)
    if(case STREQUAL "success")
        set(a 25)
        set(b 5)
        set(category "")
    elseif(case STREQUAL "pre_left")
        set(a -1)
        set(b 5)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "pre_right")
        set(a 25)
        set(b 0)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "post")
        set(a 25)
        set(b 3)
        set(category SOL-RUNTIME-ENSURE-VIOLATION)
    else()
        set(a 9223372036854775807)
        set(b 2)
        set(category SOL-RUNTIME-INTEGER-OVERFLOW)
    endif()
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${a}" "--i64=${b}" "${TEST_DIR}/minimum_order"
        RESULT_VARIABLE native_result OUTPUT_VARIABLE native_out ERROR_VARIABLE native_err)
    file(WRITE "${TEST_DIR}/minimum_order_native_${case}.stdout" "${native_out}")
    file(WRITE "${TEST_DIR}/minimum_order_native_${case}.stderr" "${native_err}")
    file(WRITE "${TEST_DIR}/minimum_order_native_${case}.exit" "${native_result}\n")
    if(category STREQUAL "")
        if(NOT "${native_result}" STREQUAL "0" OR NOT native_out STREQUAL "125\n" OR NOT native_err STREQUAL "")
            message(FATAL_ERROR "minimum order native ${case}: ${native_result} ${native_out} ${native_err}")
        endif()
    elseif(NOT "${native_result}" STREQUAL "1" OR NOT native_out STREQUAL "" OR NOT native_err MATCHES "${category}")
        message(FATAL_ERROR "minimum order native ${case}: ${native_result} ${native_out} ${native_err}")
    endif()
endforeach()
if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    set(helper_wat "-")
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(helper_wat "${TEST_DIR}/unit_price_helper_panic.wat")
        execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/unit_price_helper_panic.wasm"
            -o "${helper_wat}" RESULT_VARIABLE helper_dis_result
            OUTPUT_VARIABLE helper_dis_out ERROR_VARIABLE helper_dis_err)
        file(WRITE "${TEST_DIR}/unit_price_helper_panic_dis.stdout" "${helper_dis_out}")
        file(WRITE "${TEST_DIR}/unit_price_helper_panic_dis.stderr" "${helper_dis_err}")
        file(WRITE "${TEST_DIR}/unit_price_helper_panic_dis.exit" "${helper_dis_result}\n")
        if(NOT "${helper_dis_result}" STREQUAL "0")
            message(FATAL_ERROR "helper panic disassembly failed: ${helper_dis_result} ${helper_dis_err}")
        endif()
    endif()
    file(WRITE "${TEST_DIR}/unit_price_helper_panic.js" [=[
const fs = require('fs'), assert = require('assert'), crypto = require('crypto');
const bytes = fs.readFileSync(process.argv[2]);
const module_ = new WebAssembly.Module(bytes);
assert.deepStrictEqual(WebAssembly.Module.imports(module_), []);
const descriptors = WebAssembly.Module.exports(module_);
const functions = descriptors.filter(x => x.kind === 'function');
assert.strictEqual(functions.length, 1);
assert.strictEqual(descriptors.length, 6);
const e = new WebAssembly.Instance(module_).exports;
const call = e[functions[0].name], code = e['sol.p42.failure_code.unstable'];
const site = e['sol.p42.failure_site.unstable'], len = e['sol.p44.panic_detail_length.unstable'];
const off = e['sol.p44.panic_detail_offset.unstable'], mem = e['sol.memory.v1'];
const packet = new Uint8Array(mem.buffer);
assert.strictEqual(mem.buffer.byteLength, 65536);
assert.strictEqual(off.value, 31);
let panicSite;
for (const [a,b,failed] of [[1000n,0n,true], [1000n,4n,false],
    [-9223372036854775808n,-1n,true], [1000n,4n,false]]) {
    assert.strictEqual(call(a,b), failed ? 0n : 250n);
    assert.strictEqual(code.value, failed ? 1 : 0);
    if (failed) {
        assert.ok(site.value > 0);
        if (panicSite === undefined) panicSite = site.value;
        assert.strictEqual(site.value, panicSite);
        assert.strictEqual(len.value, 22);
        assert.deepStrictEqual(Buffer.from(packet.slice(31, 54)),
            Buffer.from('units must be positive\0'));
    } else {
        assert.strictEqual(site.value, 0);
        assert.strictEqual(len.value, 0);
        assert.strictEqual(packet[31], 0);
    }
    console.log(`${a},${b} -> ${failed ? 0 : 250}/${code.value}/${site.value}/${len.value}`);
}
console.log(`wasm-sha256=${crypto.createHash('sha256').update(bytes).digest('hex')} panic-site=${panicSite}`);
if (process.argv[3] !== '-') {
    const wat = fs.readFileSync(process.argv[3], 'utf8');
    assert.ok(wat.includes('(memory $0 1 1)'));
    assert.ok(!wat.includes('(data ') && !wat.includes('.load'));
    const matches = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
    const funcs = new Map(matches.map((m,i) => [m[1], wat.slice(m.index,
        i + 1 < matches.length ? matches[i+1].index : wat.length)]));
    const wrapperId = wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1];
    const wrapper = funcs.get(wrapperId).replace(/\s+/g, '');
    const callerId = wrapper.match(/\(call\$(\d+)/)[1];
    const caller = funcs.get(callerId).replace(/\s+/g, '');
    const helperId = caller.match(/\(call\$(\d+)/)[1];
    const helperText = funcs.get(helperId);
    assert.notStrictEqual(callerId, helperId);
    assert.ok(wrapper.includes('(global.set$global$0(i32.const0))'));
    assert.ok(wrapper.includes('(global.set$global$1(i32.const0))'));
    assert.ok(wrapper.includes('(global.set$global$3(i32.const0))'));
    assert.ok(wrapper.includes('(i32.store8(i32.const31)(i32.const0))'));
    assert.ok(caller.includes('(if(i32.ne(global.get$global$0)(i32.const0))'));
    assert.ok(!caller.includes('(global.set') && !caller.includes('(i32.store') && !caller.includes('(i64.store'));
    const callerBlocks = new Map(); let callerPc;
    for (const part of funcs.get(callerId).split('   (if\n    (i32.eq\n').slice(1)) {
        const h = part.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
        assert.ok(h); callerPc = h[1]; callerBlocks.set(Number(h[2]), part.replace(/\s+/g, ''));
    }
    assert.strictEqual(callerBlocks.size, 3);
    const route = callerBlocks.get(0).match(/\(if\(i32.ne\(global.get\$global\$0\)\(i32.const0\)\)\(then(.*?)\)\(else(.*?)\)\)\(unreachable\)/);
    assert.ok(route);
    assert.ok(route[1].includes(`(local.set$${callerPc}(i32.const1))(br$label)`));
    assert.ok(route[2].includes(`(local.set$${callerPc}(i32.const2))(br$label)`));
    assert.ok(callerBlocks.get(1).includes('(return(i64.const0))'));
    assert.ok(callerBlocks.get(2).includes('(return(local.get$'));
    const blocks = new Map();
    for (const part of helperText.split('   (if\n    (i32.eq\n').slice(1)) {
        const h = part.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
        assert.ok(h); blocks.set(Number(h[2]), part.replace(/\s+/g, ''));
    }
    assert.strictEqual(blocks.size, 3);
    assert.ok(blocks.get(0).includes('(i64.gt_s'));
    assert.ok(blocks.get(1).includes('(i64.div_s'));
    assert.ok(!blocks.get(1).includes('(i64.store') && !blocks.get(1).includes('(i32.store'));
    assert.ok(!blocks.get(2).includes('(i64.div_s'));
    assert.ok(blocks.get(2).includes('(i64.storealign=1(i32.const31)(i64.const8461454955145424501))'));
    assert.ok(blocks.get(2).includes('(i32.store8(i32.const53)(i32.const0))'));
    assert.ok(blocks.get(2).includes('(global.set$global$0(i32.const1))'));
    assert.ok(blocks.get(2).includes(`(global.set$global$1(i32.const${panicSite}))`));
    console.log(`WAT wrapper=${wrapperId} caller=${callerId} helper=${helperId}; code-selected pending; division=1 packet=2`);
}
]=])
    execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/unit_price_helper_panic.js"
        "${TEST_DIR}/unit_price_helper_panic.wasm" "${helper_wat}" RESULT_VARIABLE helper_node_result
        OUTPUT_VARIABLE helper_node_out ERROR_VARIABLE helper_node_err)
    file(WRITE "${TEST_DIR}/unit_price_helper_panic_node.stdout" "${helper_node_out}")
    file(WRITE "${TEST_DIR}/unit_price_helper_panic_node.stderr" "${helper_node_err}")
    file(WRITE "${TEST_DIR}/unit_price_helper_panic_node.exit" "${helper_node_result}\n")
    if(NOT "${helper_node_result}" STREQUAL "0")
        message(FATAL_ERROR "helper panic Node failed: ${helper_node_result} ${helper_node_out} ${helper_node_err}")
    endif()
    message(STATUS "helper panic Node:\n${helper_node_out}")
    set(minimum_order_wat "-")
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(minimum_order_wat "${TEST_DIR}/minimum_order.wat")
        execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/minimum_order.wasm" -o "${minimum_order_wat}"
            RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
        file(WRITE "${TEST_DIR}/minimum_order_dis.stdout" "${dis_out}")
        file(WRITE "${TEST_DIR}/minimum_order_dis.stderr" "${dis_err}")
        file(WRITE "${TEST_DIR}/minimum_order_dis.exit" "${dis_result}\n")
        if(NOT "${dis_result}" STREQUAL "0")
            message(FATAL_ERROR "minimum order disassembly: ${dis_result} ${dis_err}")
        endif()
    endif()
    file(WRITE "${TEST_DIR}/minimum_order.js" [=[
const fs = require("fs"), assert = require("assert");
const module_ = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
assert.deepStrictEqual(WebAssembly.Module.imports(module_), []);
const exports_ = new WebAssembly.Instance(module_, {}).exports;
const names = Object.keys(exports_);
assert.strictEqual(names.length, 3);
const functions = names.filter(n => typeof exports_[n] === "function");
assert.strictEqual(functions.length, 1);
const run = exports_[functions[0]];
assert.strictEqual(run.length, 2);
const code = exports_["sol.p42.failure_code.unstable"];
const site = exports_["sol.p42.failure_site.unstable"];
for (const [a,b,result,c,s] of [[25n,5n,125n,0,0],[-1n,5n,0n,13,5],
    [25n,0n,0n,13,5],[25n,3n,0n,14,6],
    [9223372036854775807n,2n,0n,2,4],[25n,5n,125n,0,0]]) {
    assert.strictEqual(run(a,b),result);
    assert.strictEqual(code.value,c);
    assert.strictEqual(site.value,s);
    console.log(`${a},${b}: ${result}/${c}/${s}`);
}
if (process.argv[3] !== "-") {
    const {flat, image, phase, functions} = require('./contract_wat');
    const wat = fs.readFileSync(process.argv[3], "utf8");
    const {funcs, target, caller} = functions(wat);
    const helperId = target(caller), helper = funcs.get(helperId);
    const {pc, blocks} = image(caller);
    phase(blocks.get(0), pc).lazy("(i64.ge_s(local.get$0)", "(i64.gt_s(local.get$1)", true);
    const b = new Map([...blocks].map(([id, code]) => [id, flat(code)]));
    const pre = b.get(0), post = b.get(1), invoke = b.get(2);
    assert.ok(pre.includes(`(then(local.set$${pc}(i32.const2))(br$label))`));
    assert.ok(pre.includes("(i32.const13)") && pre.includes(`(local.set$${pc}(i32.const3))`) && !pre.includes("(call$"));
    assert.ok(invoke.includes(`(local.set$12(call$${helperId}(local.get$8)(local.get$9)))`));
    assert.ok(invoke.includes(`(if(i32.ne(global.get$global$0)(i32.const0))(then(local.set$${pc}(i32.const5))(br$label))`));
    assert.ok(invoke.includes(`(else(local.set$5(local.get$12))(local.set$12(local.get$5))(local.set$6(local.get$12))(local.set$${pc}(i32.const6))(br$label))`));
    assert.ok(!b.get(5).includes("(global.set") && b.get(5).includes("(return(i64.const0))"));
    assert.ok(b.get(6).includes(`(local.set$2(local.get$12))(local.set$${pc}(i32.const1))(br$label)`));
    assert.ok(post.includes("(i64.ge_s(local.get$2)(i64.const100))"));
    assert.ok(post.includes(`(local.set$${pc}(i32.const7))`) && post.includes("(i32.const14)"));
    assert.ok(b.get(7).includes("(return(local.get$7))"));
    const h = helper.replace(/\s+/g, "");
    function subtree(text, start) {
        assert.ok(start >= 0 && text[start] === "(");
        let depth = 0;
        for (let i = start; i < text.length; ++i) {
            if (text[i] === "(") ++depth;
            if (text[i] === ")" && --depth === 0) return text.slice(start, i + 1);
        }
        throw new Error("unclosed WAT subtree");
    }
    const checked = subtree(h, h.indexOf("(if(if(resulti32)"));
    const condition = subtree(checked, 3);
    const failed = subtree(checked, 3 + condition.length);
    const multiplied = subtree(checked, 3 + condition.length + failed.length);
    assert.ok(failed.startsWith("(then") && multiplied.startsWith("(else"));
    assert.ok(failed.includes("(global.set$global$0(i32.const2))")
        && failed.includes("(global.set$global$1(i32.const4))")
        && failed.indexOf("(global.set$global$1(i32.const4))") < failed.indexOf("(return(i64.const0))")
        && !failed.includes("(i64.mul"));
    assert.ok(multiplied.includes("(i64.mul(local.get$2)(local.get$3))"));
    console.log("WAT: pre 0 -> invoke 2 or failure 3; call -> resume 5 or result 6 -> ensures 1; final 7");
}
]=])
    execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/minimum_order.js" "${TEST_DIR}/minimum_order.wasm" "${minimum_order_wat}"
        RESULT_VARIABLE node_result OUTPUT_VARIABLE node_out ERROR_VARIABLE node_err)
    file(WRITE "${TEST_DIR}/minimum_order_node.stdout" "${node_out}")
    file(WRITE "${TEST_DIR}/minimum_order_node.stderr" "${node_err}")
    file(WRITE "${TEST_DIR}/minimum_order_node.exit" "${node_result}\n")
    if(NOT "${node_result}" STREQUAL "0")
        message(FATAL_ERROR "minimum order Node: ${node_result} ${node_out} ${node_err}")
    endif()
    message(STATUS "minimum order Node:\n${node_out}")
endif()
run_case(helper_invoice 0 "${TEST_DIR}/helper_invoice" -o "${TEST_DIR}/helper_invoice.wasm")
run_case(account_credit 0 "${TEST_DIR}/account_credit" -o "${TEST_DIR}/account_credit.wasm")
run_case(requires_old 0 "${TEST_DIR}/requires_old" -o "${TEST_DIR}/requires_old.wasm")
file(MAKE_DIRECTORY "${TEST_DIR}/account_inout")
file(WRITE "${TEST_DIR}/account_inout/main.sol" [=[module example.account_inout

function bump(value: inout Int64) -> () effects { pure }
    requires { value > 0 }
    ensures { value >= 10 } {
    value = value + 1
}

@entry
public function launch(input: Int64) -> Int64 effects { pure } {
    var balance = input
    bump(balance)
    return balance
}
]=])
file(SHA256 "${TEST_DIR}/account_inout/main.sol" inout_source_sha)
if(NOT inout_source_sha STREQUAL "75825201894443c8794c9cdf17b895d515cddfab674acb38ce0acbf5bd13fff8")
    message(FATAL_ERROR "account inout C/CLI source digest mismatch: ${inout_source_sha}")
endif()
run_case(account_inout 0 "${TEST_DIR}/account_inout" -o "${TEST_DIR}/account_inout.wasm")
file(SHA256 "${TEST_DIR}/account_inout.wasm" inout_sha)
if(NOT inout_sha STREQUAL "458d36da6f0f6abb51bae81d67a0d6b5dd9bbb5317d6536c361fede6d0589535")
    message(FATAL_ERROR "account inout C/CLI Wasm digest mismatch: ${inout_sha}")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/account_inout_variant")
file(READ "${TEST_DIR}/account_inout/main.sol" inout_variant)
string(REPLACE "value >= 10" "value >= 11" inout_variant "${inout_variant}")
string(REPLACE "value + 1" "value + 2" inout_variant "${inout_variant}")
file(WRITE "${TEST_DIR}/account_inout_variant/main.sol" "${inout_variant}")
run_case(account_inout_variant 0 "${TEST_DIR}/account_inout_variant" -o "${TEST_DIR}/account_inout_variant.wasm")
foreach(case IN ITEMS success9 success10 pre post overflow recovery)
    if(case STREQUAL "success9" OR case STREQUAL "recovery")
        set(value 9)
        set(expected "10\n")
        set(category "")
    elseif(case STREQUAL "success10")
        set(value 10)
        set(expected "11\n")
        set(category "")
    elseif(case STREQUAL "pre")
        set(value 0)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "post")
        set(value 1)
        set(category SOL-RUNTIME-ENSURE-VIOLATION)
    else()
        set(value 9223372036854775807)
        set(category SOL-RUNTIME-INTEGER-OVERFLOW)
    endif()
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${value}" "${TEST_DIR}/account_inout"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    file(WRITE "${TEST_DIR}/account_inout_native_${case}.stdout" "${out}")
    file(WRITE "${TEST_DIR}/account_inout_native_${case}.stderr" "${err}")
    if(category STREQUAL "")
        if(NOT "${result}" STREQUAL "0" OR NOT out STREQUAL expected OR NOT err STREQUAL "")
            message(FATAL_ERROR "account inout native ${case}: ${result} ${out} ${err}")
        endif()
    elseif(NOT "${result}" STREQUAL "1" OR NOT out STREQUAL "" OR NOT err MATCHES "${category}")
        message(FATAL_ERROR "account inout native ${case}: ${result} ${out} ${err}")
    endif()
endforeach()
foreach(shape IN ITEMS plain missing computed compound snapshot twice extra changed_input)
    file(MAKE_DIRECTORY "${TEST_DIR}/inout_${shape}")
    set(pre "requires { value > 0 }")
    set(post "ensures { value >= 10 }")
    set(calls "bump(balance)")
    set(body "value = value + 1")
    set(initial "input")
    if(shape STREQUAL "plain")
        set(pre "")
        set(post "")
    elseif(shape STREQUAL "missing")
        set(post "")
    elseif(shape STREQUAL "computed")
        set(pre "requires { value + 1 > 0 }")
    elseif(shape STREQUAL "compound")
        set(pre "requires { value > 0 && value > 1 }")
    elseif(shape STREQUAL "snapshot")
        set(post "ensures { value >= old(value) }")
    elseif(shape STREQUAL "twice")
        set(calls "bump(balance) bump(balance)")
    elseif(shape STREQUAL "extra")
        set(body "value = value + 1 value = value + 1")
    elseif(shape STREQUAL "changed_input")
        set(initial "input + 1")
    endif()
    file(WRITE "${TEST_DIR}/inout_${shape}/main.sol"
        "module example.inout_${shape}\nfunction bump(value: inout Int64) -> () effects { pure } ${pre} ${post} { ${body} }\n@entry\npublic function launch(input: Int64) -> Int64 effects { pure } { var balance = ${initial} ${calls} return balance }\n")
    run_case(inout_${shape} 1 "${TEST_DIR}/inout_${shape}" -o "${TEST_DIR}/inout_${shape}.wasm")
    if(EXISTS "${TEST_DIR}/inout_${shape}.wasm")
        message(FATAL_ERROR "inout ${shape} published an artifact")
    endif()
    if(shape STREQUAL "snapshot")
        if(NOT inout_${shape}_error MATCHES "concrete program failed \\(outcome 4\\)")
            message(FATAL_ERROR "inout snapshot upstream rejection mismatch: ${inout_${shape}_error}")
        endif()
        message(STATUS "inout snapshot: upstream concrete-program rejection")
    else()
        if(NOT inout_${shape}_error MATCHES "unsupported scalar Wasm closure")
            message(FATAL_ERROR "inout ${shape} scalar rejection mismatch: ${inout_${shape}_error}")
        endif()
        message(STATUS "inout ${shape}: scalar rejection")
    endif()
endforeach()
foreach(shape IN ITEMS projection wrong_slot wrong_result alias)
    file(MAKE_DIRECTORY "${TEST_DIR}/inout_${shape}")
    if(shape STREQUAL "projection")
        set(program "record Box { value: Int64 }\nfunction bump(value: inout Int64) -> () effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 }\n@entry\npublic function launch(input: Int64) -> Int64 effects { pure } { var box = Box { value = input } bump(box.value) return box.value }\n")
    elseif(shape STREQUAL "wrong_slot")
        set(program "function bump(other: Int64, value: inout Int64) -> () effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 }\n@entry\npublic function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(1, balance) return balance }\n")
    elseif(shape STREQUAL "wrong_result")
        set(program "function bump(value: inout Int64) -> Int64 effects { pure } requires { value > 0 } ensures { value >= 10 } { value = value + 1 return value }\n@entry\npublic function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance) return balance }\n")
    else()
        set(program "function bump(left: inout Int64, right: inout Int64) -> () effects { pure } { left = left + 1 right = right + 1 }\n@entry\npublic function launch(input: Int64) -> Int64 effects { pure } { var balance = input bump(balance, balance) return balance }\n")
    endif()
    file(WRITE "${TEST_DIR}/inout_${shape}/main.sol" "module example.inout_${shape}\n${program}")
    run_case(inout_${shape} 1 "${TEST_DIR}/inout_${shape}" -o "${TEST_DIR}/inout_${shape}.wasm")
    if(EXISTS "${TEST_DIR}/inout_${shape}.wasm")
        message(FATAL_ERROR "inout ${shape} published an artifact")
    endif()
    if(shape STREQUAL "alias")
        if(NOT inout_${shape}_error MATCHES "SOL-OWNERSHIP-002")
            message(FATAL_ERROR "inout alias expected ownership rejection: ${inout_${shape}_error}")
        endif()
    elseif(shape STREQUAL "projection")
        if(NOT inout_${shape}_error MATCHES "SOL-MIR-001: contracted inout requires a whole owned local")
            message(FATAL_ERROR "inout projection expected MIR rejection: ${inout_${shape}_error}")
        endif()
    else()
        if(NOT inout_${shape}_error MATCHES "SOL-MIR-001: callable is outside the initial P1a MIR checkpoint")
            message(FATAL_ERROR "inout ${shape} expected MIR rejection: ${inout_${shape}_error}")
        endif()
    endif()
    message(STATUS "inout ${shape}: upstream rejection: ${inout_${shape}_error}")
endforeach()
run_case(inout_callback 1 "${FIXTURE_DIR}/p43_callback_inout" -o "${TEST_DIR}/inout_callback.wasm")
if(NOT inout_callback_error MATCHES "unsupported scalar Wasm closure" OR EXISTS "${TEST_DIR}/inout_callback.wasm")
    message(FATAL_ERROR "inout callback rejection mismatch: ${inout_callback_error}")
endif()
file(MAKE_DIRECTORY "${TEST_DIR}/inout_public")
file(WRITE "${TEST_DIR}/inout_public/main.sol"
    "module example.inout_public\n@entry\npublic function launch(input: inout Int64) -> Int64 effects { pure } { return input }\n")
run_case(inout_public 1 "${TEST_DIR}/inout_public" -o "${TEST_DIR}/inout_public.wasm")
if(NOT inout_public_error MATCHES "SOL-ENTRY-003" OR EXISTS "${TEST_DIR}/inout_public.wasm")
    message(FATAL_ERROR "public inout rejection mismatch: ${inout_public_error}")
endif()
foreach(case IN ITEMS pre post overflow success)
    if(case STREQUAL "pre")
        set(a -9223372036854775808)
        set(b -1)
        set(expected_exit 1)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "post")
        set(a 500)
        set(b -25)
        set(expected_exit 1)
        set(category SOL-RUNTIME-ENSURE-VIOLATION)
    elseif(case STREQUAL "overflow")
        set(a 9223372036854775807)
        set(b 1)
        set(expected_exit 1)
        set(category SOL-RUNTIME-INTEGER-OVERFLOW)
    else()
        set(a 500)
        set(b 125)
        set(expected_exit 0)
        set(category "")
    endif()
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${a}" "--i64=${b}" "${TEST_DIR}/requires_old"
        RESULT_VARIABLE native_result OUTPUT_VARIABLE native_out ERROR_VARIABLE native_err)
    file(WRITE "${TEST_DIR}/requires_old_native_${case}.stdout" "${native_out}")
    file(WRITE "${TEST_DIR}/requires_old_native_${case}.stderr" "${native_err}")
    if(NOT "${native_result}" STREQUAL "${expected_exit}")
        message(FATAL_ERROR "requires-old native ${case}: ${native_result} ${native_out} ${native_err}")
    endif()
    if(case STREQUAL "success")
        if(NOT native_out STREQUAL "625\n" OR NOT native_err STREQUAL "")
            message(FATAL_ERROR "requires-old native success: ${native_out} ${native_err}")
        endif()
    elseif(NOT native_out STREQUAL "" OR NOT native_err MATCHES "${category}")
        message(FATAL_ERROR "requires-old native ${case}: ${native_out} ${native_err}")
    endif()
endforeach()
foreach(case IN ITEMS pre_left pre_right post zero success)
    if(case STREQUAL "pre_left")
        set(a -9223372036854775808)
        set(b 1)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "pre_right")
        set(a 0)
        set(b -9223372036854775808)
        set(category SOL-RUNTIME-REQUIRE-VIOLATION)
    elseif(case STREQUAL "post")
        set(a 100)
        set(b 125)
        set(category SOL-RUNTIME-ENSURE-VIOLATION)
    elseif(case STREQUAL "zero")
        set(a 100)
        set(b 100)
        set(category "")
        set(expected_output "0\n")
    else()
        set(a 500)
        set(b 125)
        set(category "")
        set(expected_output "375\n")
    endif()
    execute_process(COMMAND "${SOL_EXECUTABLE}" run "--i64=${a}" "--i64=${b}" "${TEST_DIR}/mixed_compound"
        RESULT_VARIABLE native_result OUTPUT_VARIABLE native_out ERROR_VARIABLE native_err)
    file(WRITE "${TEST_DIR}/mixed_compound_native_${case}.stdout" "${native_out}")
    file(WRITE "${TEST_DIR}/mixed_compound_native_${case}.stderr" "${native_err}")
    if(category STREQUAL "")
        if(NOT "${native_result}" STREQUAL "0" OR NOT native_out STREQUAL expected_output OR NOT native_err STREQUAL "")
            message(FATAL_ERROR "mixed compound native ${case}: ${native_result} ${native_out} ${native_err}")
        endif()
    elseif(NOT "${native_result}" STREQUAL "1" OR NOT native_out STREQUAL "" OR NOT native_err MATCHES "${category}")
        message(FATAL_ERROR "mixed compound native ${case}: ${native_result} ${native_out} ${native_err}")
    endif()
endforeach()
run_case(unit_price_guard 0 "${TEST_DIR}/unit_price_guard" -o "${TEST_DIR}/unit_price_guard.wasm")
foreach(case IN ITEMS quote balance)
    set(name "scalar_contract_${case}")
    set(package "${FIXTURE_DIR}/../emit_wasm_cli/${name}")
    set(wasm "${TEST_DIR}/${name}.wasm")
    run_case(${name} 0 "${package}" -o "${wasm}")
    run_case(${name}_repeat 0 "${package}" -o "${wasm}.repeat")
    run_case(${name}_no_clobber 1 "${package}" -o "${wasm}")
    file(SHA256 "${wasm}" first)
    file(SHA256 "${wasm}.repeat" repeat)
    if(NOT first STREQUAL repeat OR NOT ${name}_no_clobber_error MATCHES "output already exists")
        message(FATAL_ERROR "${name} repeat/no-clobber changed the guest")
    endif()
    message(STATUS "${name} Wasm sha256=${first}")
    set(${case}_wat "-")
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(${case}_wat "${TEST_DIR}/${name}.wat")
        execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${wasm}" -o "${${case}_wat}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        file(WRITE "${TEST_DIR}/${name}_dis.stdout" "${out}")
        file(WRITE "${TEST_DIR}/${name}_dis.stderr" "${err}")
        file(WRITE "${TEST_DIR}/${name}_dis.exit" "${result}\n")
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "${name} WAT: ${result} ${out} ${err}")
        endif()
    endif()
endforeach()
foreach(case IN ITEMS nullary requires_only ensures_only)
    file(MAKE_DIRECTORY "${TEST_DIR}/scalar_contract_${case}")
endforeach()
file(WRITE "${TEST_DIR}/scalar_contract_nullary/main.sol" [=[module example.scalar_contract_nullary
@entry
public function launch() -> Int64 effects { pure } requires { (if true == !false { 2 } else { 3 }) < 3 } { return 42 }
]=])
file(WRITE "${TEST_DIR}/scalar_contract_requires_only/main.sol" [=[module example.scalar_contract_requires_only
function identity(n: Int64) -> Int64 effects { pure } { return n }
@entry
public function launch(n: Int64) -> Int64 effects { pure } requires { (n != 0) == !false } { return identity(n) }
]=])
file(WRITE "${TEST_DIR}/scalar_contract_ensures_only/main.sol" [=[module example.scalar_contract_ensures_only
function identity(n: Int64) -> Int64 effects { pure } { return n }
@entry
public function launch(n: Int64) -> Int64 effects { pure } ensures { result >= 0 } { return identity(n) }
]=])
foreach(case IN ITEMS nullary requires_only ensures_only)
    set(name "scalar_contract_${case}")
    run_case(${name} 0 "${TEST_DIR}/${name}" -o "${TEST_DIR}/${name}.wasm")
endforeach()
if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    file(WRITE "${TEST_DIR}/scalar_contract.js" [=[
const fs = require('fs'), assert = require('assert');
const {flat, image, phase, functions} = require('./contract_wat');
const [label, path, sourcePath, watPath] = process.argv.slice(2);
const source = fs.readFileSync(sourcePath);
const m = new WebAssembly.Module(fs.readFileSync(path));
assert.deepStrictEqual(WebAssembly.Module.imports(m), []);
const exported = WebAssembly.Module.exports(m), fn = exported.find(x => x.kind === 'function');
const code = 'sol.p42.failure_code.unstable', site = 'sol.p42.failure_site.unstable';
assert.ok(fn && fn.name.startsWith('sol.e1.'));
assert.deepStrictEqual(exported.map(x => x.name).sort(), [fn.name, code, site].sort());
const e = new WebAssembly.Instance(m).exports, run = e[fn.name];
assert.strictEqual(run.length, 2);

const sections = WebAssembly.Module.customSections(m, 'sol.p42.provenance.v1');
assert.strictEqual(sections.length, 1);
const bytes = Buffer.from(sections[0]); let p = 0;
const take = n => { const s = bytes.toString('utf8', p, p+n); p += n; return s; };
const u32 = () => { const x = bytes.readUInt32LE(p); p += 4; return x; };
assert.strictEqual(take(4), 'P42P'); assert.strictEqual(u32(), 1);
const count = u32(), records = [];
for (let rank = 1; rank <= count; ++rank) {
    const tag = bytes[p++], kind = bytes[p++];
    assert.strictEqual(bytes.readUInt16LE(p), 0); p += 2;
    const path = take(u32()), start = u32(), end = u32(), symbol = take(u32()), ordinal = u32();
    records.push({rank, tag, kind, path, start, end, symbol, ordinal});
}
assert.strictEqual(p, bytes.length);
function find(text, kind, owner) {
    const start = source.indexOf(text), end = start + Buffer.byteLength(text);
    const hits = records.filter(r => r.tag === 3 && r.kind === kind && r.path === 'main.sol'
        && r.start === start && r.end === end && r.symbol === owner);
    assert.ok(start >= 0 && hits.length === 1, text);
    console.log(`${label} provenance ${JSON.stringify(hits[0])}`);
    return hits[0].rank;
}
function packet(a, b, value, error, rank) {
    const actual = [run(a,b), e[code].value, e[site].value];
    console.log(`${label} ${a},${b}: ${actual.join('/')}`);
    assert.deepStrictEqual(actual, [value, error, rank]);
}
const entry = fn.name.replace(/^sol\.e1\./, 'sol.i1.');
const max = 9223372036854775807n;
if (label === 'quote') {
    // Whole typed obligation span: MIR excludes the nonsemantic final ')'.
    const pre = find('total > 0 && (hours == 0 || hours <= total', 8, entry);
    const post = find('result >= 10 && result != total', 8, entry);
    const add = find('total + 1', 0, entry);
    const leaf = records.find(r => r.tag === 2 && r.start === source.indexOf('function per_hour')).symbol;
    assert.notStrictEqual(entry, leaf);
    const div = find('total / hours', 0, leaf);
    packet(0n, 0n, 0n, 13, pre);
    packet(max, 0n, 0n, 2, add);
    packet(20n, 0n, 0n, 3, div);
    packet(20n, 1n, 0n, 14, post); // Early result 20 passes the floor, fails inequality.
    packet(8n, 2n, 0n, 14, post);  // Helper result 9 fails the floor, skips inequality.
    packet(20n, 2n, 15n, 0, 0);
} else {
    const pre = find('adjustment != 0 && (balance >= 0 || adjustment > 0', 8, entry);
    const post = find('if result == 0 { true } else { result >= old(balance) && !(result > 100) }', 8, entry);
    const add = find('balance + adjustment', 0, entry);
    packet(-1n, 0n, 0n, 13, pre);
    packet(max, 1n, 0n, 2, add);
    packet(50n, -2n, 0n, 14, post);
    packet(100n, 1n, 0n, 14, post);
    packet(20n, -20n, 0n, 0, 0);
    packet(80n, 10n, 90n, 0, 0);
}

if (watPath !== '-') {
    const wat = fs.readFileSync(watPath, 'utf8');
    const {caller, funcs, target} = functions(wat);
    const {pc, blocks} = image(caller);
    const pre = phase(blocks.get(0), pc), post = phase(blocks.get(1), pc);
    if (label === 'quote') {
        pre.lazy('(i64.gt_s(local.get$0)', '(i64.eq(local.get$1)', true);
        pre.lazy('(i64.eq(local.get$1)', '(i64.le_s(local.get$1)(local.get$0))', false);
        post.lazy('(i64.ge_s', '(i64.ne', true);
        assert.strictEqual(funcs.size, 4);
        assert.ok(!flat(blocks.get(0)).includes('(call$') && !flat(blocks.get(1)).includes('(call$'));
        const middle = funcs.get(target(caller));
        const leaf = funcs.get(target(middle));
        assert.ok(flat(leaf).includes('(i64.div_s') && !flat(leaf).includes('(call$'));
        const callBlock = [...blocks.values()].find(block => block.includes('(call $'));
        assert.ok(callBlock.indexOf('(i64.add') >= 0 && callBlock.indexOf('(i64.add') < callBlock.indexOf('(call $'));
        assert.ok(flat(caller).includes(`(local.set$${pc}(i32.const1))(br$label)`));
        console.log('quote WAT: lazy nested pre and post; checked operand before ordinary two-hop call');
    } else {
        assert.strictEqual(funcs.size, 2);
        pre.lazy('(i64.ne(local.get$1)', '(i64.ge_s(local.get$0)', true);
        pre.lazy('(i64.ge_s(local.get$0)', '(i64.gt_s(local.get$1)', false);
        const epilogue = flat(blocks.get(1));
        const snapshot = epilogue.match(/\(i64.ge_s\(local.get\$\d+\)\(local.get\$(\d+)\)\)/)[1];
        post.lazy('(i64.eq(', `(local.get$${snapshot})`, false);
        post.lazy('(i64.ge_s', '(i64.gt_s', true);
        post.where('(i64.eqz');
        const formal = flat(blocks.get(0)).match(/\(local.set\$(\d+)\(local.get\$0\)\)/)[1];
        const capture = `(local.set$${snapshot}(local.get$${formal}))`;
        const clear = `(local.set$${snapshot}(i64.const0))`;
        const body = flat(blocks.get(2));
        assert.ok(body.indexOf(capture) >= 0 && body.indexOf(capture) < body.indexOf('(i64.add'));
        assert.ok(flat(blocks.get(0)).includes(`(then(local.set$${pc}(i32.const2))(br$label))`));
        for (const id of [0, 3, 4]) assert.ok(!flat(blocks.get(id)).includes(`(local.set$${snapshot}(`));
        for (const id of [2, 5, 6, 7]) assert.strictEqual(flat(blocks.get(id)).split(clear).length, 2);
        assert.strictEqual(flat(caller).split(clear).length, 5);
        assert.strictEqual(flat(caller).split(capture).length, 2);
        assert.ok(body.indexOf(clear) < body.indexOf('(return(i64.const0))'));
        console.log(`balance WAT: ${capture}, no precondition-path drop, four authenticated postcapture exits; zero skips old`);
    }
}
]=])
    foreach(case IN ITEMS quote balance)
        set(name "scalar_contract_${case}")
        set(package "${FIXTURE_DIR}/../emit_wasm_cli/${name}")
        execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/scalar_contract.js"
            "${case}" "${TEST_DIR}/${name}.wasm" "${package}/main.sol" "${${case}_wat}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        file(WRITE "${TEST_DIR}/${name}_node.stdout" "${out}")
        file(WRITE "${TEST_DIR}/${name}_node.stderr" "${err}")
        file(WRITE "${TEST_DIR}/${name}_node.exit" "${result}\n")
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "${name} Node/WAT: ${result} ${out} ${err}")
        endif()
        message(STATUS "${out}")
    endforeach()
    file(WRITE "${TEST_DIR}/contract_arities.js" [=[
const fs = require('fs'), assert = require('assert');
for (const [name, arity, calls] of [
    ['nullary', 0, [[[], 42n, 0]]],
    ['requires_only', 1, [[[0n], 0n, 13], [[6n], 6n, 0]]],
    ['ensures_only', 1, [[[-1n], 0n, 14], [[7n], 7n, 0]]]]) {
    const m = new WebAssembly.Module(fs.readFileSync(`${__dirname}/scalar_contract_${name}.wasm`));
    const e = new WebAssembly.Instance(m).exports;
    const run = e[Object.keys(e).find(k => k.startsWith('sol.e1.'))];
    assert.strictEqual(run.length, arity);
    for (const [args, result, code] of calls) {
        assert.strictEqual(run(...args), result);
        assert.strictEqual(e['sol.p42.failure_code.unstable'].value, code);
        assert.strictEqual(e['sol.p42.failure_site.unstable'].value > 0, code !== 0);
    }
}
]=])
    execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/contract_arities.js"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "independent scalar contract phases/arity: ${result} ${out} ${err}")
    endif()
endif()
foreach(shape IN ITEMS and_or and_nested or_lookalike ensure_gt paired_or paired_nested paired_if
        paired_gt paired_helper two_helpers requires_old_other requires_old_compound minimum_order_or
        minimum_order_two_calls strict_duplicate duplicate_formal)
    run_case(${shape} 0 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
endforeach()
foreach(shape IN ITEMS and_computed or_computed paired_computed computed_old requires_old_computed
        requires_old_multiple requires_old_helper unguarded_unreachable guard_if_lookalike
        two_statement_guards minimum_order_helper_contract strict_computed)
    run_case(${shape} 1 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
    if(shape MATCHES "^minimum_order_")
        file(WRITE "${TEST_DIR}/${shape}.stderr" "${${shape}_error}")
        file(WRITE "${TEST_DIR}/${shape}.stdout" "")
        file(WRITE "${TEST_DIR}/${shape}.exit" "1\n")
    endif()
    if(NOT ${shape}_error MATCHES "unsupported scalar Wasm closure"
        OR EXISTS "${TEST_DIR}/${shape}.wasm")
        message(FATAL_ERROR "${shape} rejection mismatch: ${${shape}_error}")
    endif()
endforeach()
function(verify_legacy_lazy_wat wat_path kind)
    file(READ "${wat_path}" wat)
    string(REGEX REPLACE "[ \n\r\t]+" "" flat_wat "${wat}")
    # The exported wrapper calls $0 with the original arguments. Match the
    # complete entry-phase prefix of $0, not opcodes elsewhere in the module.
    if(NOT flat_wat MATCHES "\\(export\"sol\\.e1\\.[^\"]+\"\\(func\\$1\\)\\)")
        message(FATAL_ERROR "${kind} WAT has no expected entry export: ${wat_path}")
    endif()
    set(wrapper [=[
        (func$1(param$0i64)(param$1i64)(resulti64)
        (global.set$global$0(i32.const0))(global.set$global$1(i32.const0))
        (return(call$0(local.get$0)(local.get$1))))
    ]=])
    string(REGEX REPLACE "[ \n\r\t]+" "" wrapper "${wrapper}")
    string(FIND "${flat_wat}" "${wrapper}" wrapper_pos)
    if(wrapper_pos LESS 0)
        message(FATAL_ERROR "${kind} WAT entry wrapper mismatch: ${wat_path}")
    endif()
    if(kind STREQUAL "AND")
        set(prefix [=[
            (func$0(param$0i64)(param$1i64)(resulti64)
            (local$2i64)(local$3i64)(local$4i64)(local$5i64)(local$6i64)
            (local$7i64)(local$8i64)(local$9i64)(local$10i64)(local$11i64)
            (local$12i64)(local$13i64)(local$14i64)(local$15i64)(local$16i64)
            (local$17i32)(local$18i32)(local$19i32)(local$20i32)
            (local.set$19(i32.const0))(loop$label
            (if(i32.eq(local.get$19)(i32.const0))(then
            (local.set$6(local.get$0))(local.set$17(i32.const1))
            (local.set$7(local.get$1))(local.set$18(i32.const1))
            (local.set$20(i32.const0))
            (if(i32.eq(local.get$20)(i32.const0))(then
              (local.set$10(i64.const0))
              (local.set$11(i64.extend_i32_u(i64.gt_s(local.get$1)(local.get$10))))
              (if(i32.wrap_i64(local.get$11))
                (then(local.set$20(i32.const1)))(else(local.set$20(i32.const2))))))
            (if(i32.eq(local.get$20)(i32.const1))(then
              (local.set$15(i64.extend_i32_u(i64.ge_s(local.get$0)(local.get$1))))
              (local.set$8(local.get$15))(local.set$12(local.get$8))
              (local.set$20(i32.const3))))
            (if(i32.eq(local.get$20)(i32.const2))(then
              (local.set$16(i64.const0))(local.set$8(local.get$16))
              (local.set$12(local.get$8))(local.set$20(i32.const3))))
            (if(i32.wrap_i64(local.get$12))
        ]=])
    else()
        set(prefix [=[
            (func$0(param$0i64)(param$1i64)(resulti64)
            (local$2i64)(local$3i64)(local$4i64)(local$5i64)(local$6i64)
            (local$7i64)(local$8i64)(local$9i64)(local$10i64)(local$11i64)
            (local$12i64)(local$13i64)(local$14i64)(local$15i64)(local$16i64)
            (local$17i64)(local$18i64)(local$19i32)(local$20i32)
            (local$21i32)(local$22i32)
            (local.set$21(i32.const0))(loop$label
            (if(i32.eq(local.get$21)(i32.const0))(then
            (local.set$8(local.get$0))(local.set$19(i32.const1))
            (local.set$9(local.get$1))(local.set$20(i32.const1))
            (local.set$22(i32.const0))
            (if(i32.eq(local.get$22)(i32.const0))(then
              (local.set$12(i64.const10000))
              (local.set$13(i64.extend_i32_u(i64.ge_s(local.get$0)(local.get$12))))
              (if(i32.wrap_i64(local.get$13))
                (then(local.set$22(i32.const2)))(else(local.set$22(i32.const1))))))
            (if(i32.eq(local.get$22)(i32.const2))(then
              (local.set$18(i64.const1))(local.set$10(local.get$18))
              (local.set$14(local.get$10))(local.set$22(i32.const3))))
            (if(i32.eq(local.get$22)(i32.const1))(then
              (local.set$16(i64.const12))
              (local.set$17(i64.extend_i32_u(i64.ge_s(local.get$1)(local.get$16))))
              (local.set$10(local.get$17))(local.set$14(local.get$10))
              (local.set$22(i32.const3))))
            (if(i32.wrap_i64(local.get$14))
        ]=])
    endif()
    # The contiguous prefix binds each constant, branch destination, arm
    # result and edge copy all the way to the consuming contract branch.
    string(REGEX REPLACE "[ \n\r\t]+" "" prefix "${prefix}")
    string(FIND "${flat_wat}" "${prefix}" prefix_pos)
    if(prefix_pos LESS 0)
        message(FATAL_ERROR "lazy ${kind} selector/operands/join mismatch: ${wat_path}")
    endif()
    message(STATUS "verified lazy ${kind} WAT: ${wat_path}")
endfunction()

if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/and_withdrawal.wasm"
        -o "${TEST_DIR}/and_withdrawal.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/wasm_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/wasm_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
    verify_legacy_lazy_wat("${TEST_DIR}/and_withdrawal.wat" AND)
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/discount.wasm"
        -o "${TEST_DIR}/discount.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/discount_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/discount_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "discount wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
    verify_legacy_lazy_wat("${TEST_DIR}/discount.wat" OR)
    if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
        file(WRITE "${TEST_DIR}/contract_lazy.js" [=[
const fs = require('fs'), {image, phase, functions} = require('./contract_wat');
for (const [name, op, right, onTrue] of [
    ['and_withdrawal', '(i64.gt_s(local.get$1)', '(i64.ge_s(local.get$0)(local.get$1))', true],
    ['discount', '(i64.ge_s(local.get$0)', '(i64.ge_s(local.get$1)', false]]) {
    const {caller} = functions(fs.readFileSync(`${__dirname}/${name}.wat`, 'utf8'));
    const {pc, blocks} = image(caller);
    phase(blocks.get(0), pc).lazy(op, right, onTrue);
}
]=])
        execute_process(COMMAND $ENV{SOL_TEST_NODE_COMMAND} "${TEST_DIR}/contract_lazy.js"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT "${result}" STREQUAL "0")
            message(FATAL_ERROR "legacy lazy contract WAT: ${result} ${out} ${err}")
        endif()
    endif()
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/account_credit.wasm"
        -o "${TEST_DIR}/account_credit.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/account_credit_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/account_credit_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "account credit wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
    file(READ "${TEST_DIR}/account_credit.wat" wat)
    string(REGEX REPLACE "[ \n\r\t]+" "" flat_wat "${wat}")
    string(REGEX MATCH "\\(local.set\\$([0-9]+)\\(local.get\\$0\\)\\)" formal_set "${flat_wat}")
    set(formal_local "${CMAKE_MATCH_1}")
    if(formal_set STREQUAL "")
        message(FATAL_ERROR "missing materialized balance local in account credit WAT")
    endif()
    string(REGEX MATCH "\\(local.set\\$([0-9]+)\\(local.get\\$${formal_local}\\)\\)" capture_set "${flat_wat}")
    set(snapshot_local "${CMAKE_MATCH_1}")
    if(capture_set STREQUAL "" OR snapshot_local STREQUAL formal_local
        OR snapshot_local STREQUAL "0" OR snapshot_local STREQUAL "1")
        message(FATAL_ERROR "missing distinct snapshot copy in account credit WAT")
    endif()
    string(FIND "${flat_wat}" "${formal_set}" formal_pos)
    string(FIND "${flat_wat}" "${capture_set}" capture_pos)
    string(FIND "${flat_wat}" "(i64.add" addition_pos)
    string(REGEX MATCH "\\(i64.ge_s\\(local.get\\$([0-9]+)\\)\\(local.get\\$${snapshot_local}\\)\\)" comparison "${flat_wat}")
    set(result_local "${CMAKE_MATCH_1}")
    if(formal_pos LESS 0 OR capture_pos LESS formal_pos OR addition_pos LESS capture_pos
        OR comparison STREQUAL "" OR result_local STREQUAL snapshot_local)
        message(FATAL_ERROR "snapshot capture/order/comparison mismatch in account credit WAT")
    endif()
    string(REGEX MATCHALL "\\(local.set\\$${snapshot_local}\\(i64.const0\\)\\)" clears "${flat_wat}")
    list(LENGTH clears clear_count)
    if(NOT clear_count EQUAL 4)
        message(FATAL_ERROR "expected four terminal snapshot clears in account credit WAT, got ${clear_count}")
    endif()
    message(STATUS "verified account credit snapshot local ${snapshot_local}: ${TEST_DIR}/account_credit.wat")
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/requires_old.wasm"
        -o "${TEST_DIR}/requires_old.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/requires_old_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/requires_old_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "requires-old wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/mixed_compound.wasm"
        -o "${TEST_DIR}/mixed_compound.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/mixed_compound_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/mixed_compound_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "mixed compound wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
    execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/account_inout.wasm"
        -o "${TEST_DIR}/account_inout.wat"
        RESULT_VARIABLE dis_result OUTPUT_VARIABLE dis_out ERROR_VARIABLE dis_err)
    file(WRITE "${TEST_DIR}/account_inout_dis.stdout" "${dis_out}")
    file(WRITE "${TEST_DIR}/account_inout_dis.stderr" "${dis_err}")
    if(NOT "${dis_result}" STREQUAL "0")
        message(FATAL_ERROR "account inout wasm-dis failed: ${dis_result} ${dis_out} ${dis_err}")
    endif()
endif()
run_case(unsupported_price 1 "${TEST_DIR}/unsupported_price" -o "${TEST_DIR}/unsupported_price.wasm")
if(NOT unsupported_price_error MATCHES "unsupported scalar Wasm closure"
    OR EXISTS "${TEST_DIR}/unsupported_price.wasm")
    message(FATAL_ERROR "unsupported price rejection mismatch: ${unsupported_price_error}")
endif()
if(DEFINED ENV{SOL_TEST_NODE_COMMAND} AND NOT "$ENV{SOL_TEST_NODE_COMMAND}" STREQUAL "")
    set(panic_wat "-")
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(panic_wat "${TEST_DIR}/unit_price_panic.wat")
        execute_process(COMMAND "$ENV{SOL_TEST_WASM_DIS}" "${TEST_DIR}/unit_price_panic.wasm"
            -o "${panic_wat}" RESULT_VARIABLE panic_dis_result
            OUTPUT_VARIABLE panic_dis_out ERROR_VARIABLE panic_dis_err)
        file(WRITE "${TEST_DIR}/panic_dis.stdout" "${panic_dis_out}")
        file(WRITE "${TEST_DIR}/panic_dis.stderr" "${panic_dis_err}")
        file(WRITE "${TEST_DIR}/panic_dis.exit" "${panic_dis_result}\n")
        if(NOT "${panic_dis_result}" STREQUAL "0")
            message(FATAL_ERROR "panic disassembly failed: ${panic_dis_result} ${panic_dis_err}")
        endif()
    endif()
    file(WRITE "${TEST_DIR}/price.js" [=[
const fs = require('fs');
const assert = require('assert');
const module_ = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
assert.strictEqual(WebAssembly.Module.imports(module_).length, 0);
const instance = new WebAssembly.Instance(module_);
const functions = WebAssembly.Module.exports(module_).filter(e => e.kind === 'function');
assert.strictEqual(functions.length, 1);
const run = instance.exports[functions[0].name];
assert.strictEqual(run.length, 2);
const code = instance.exports['sol.p42.failure_code.unstable'];
const site = instance.exports['sol.p42.failure_site.unstable'];
for (const [price, quantity, expected] of [[125n, 4n, 500n], [300n, 3n, 900n]]) {
    code.value = 7; site.value = 9;
    const result = run(price, quantity);
    assert.strictEqual(result, expected);
    assert.strictEqual(code.value, 0); assert.strictEqual(site.value, 0);
    console.log(result.toString());
}
assert.strictEqual(run(9223372036854775807n, 2n), 0n);
assert.strictEqual(code.value, 2); assert.ok(site.value > 0);
assert.strictEqual(run(125n, 4n), 500n);
assert.strictEqual(code.value, 0); assert.strictEqual(site.value, 0);
assert.strictEqual(WebAssembly.Module.exports(module_).length, 3);
const panicNames = [
    'sol.p42.failure_code.unstable', 'sol.p42.failure_site.unstable', 'sol.memory.v1',
    'sol.p44.panic_detail_offset.unstable', 'sol.p44.panic_detail_length.unstable'
];
const cases = [
    [process.argv[3], Buffer.from('units must be positive')],
    [process.argv[4], Buffer.alloc(0)],
    [process.argv[5], Buffer.from('\n\t"\\')],
    [process.argv[6], Buffer.concat([Buffer.alloc(189, 97), Buffer.from('é')])]
];
for (const [path, expected] of cases) {
    const module = new WebAssembly.Module(fs.readFileSync(path));
    assert.deepStrictEqual(WebAssembly.Module.imports(module), []);
    const described = WebAssembly.Module.exports(module);
    const fn = described.filter(x => x.kind === 'function');
    assert.strictEqual(fn.length, 1);
    assert.deepStrictEqual(described.map(x => x.name).sort(), [...panicNames, fn[0].name].sort());
    const e = new WebAssembly.Instance(module).exports;
    const call = e[fn[0].name], c = e[panicNames[0]], s = e[panicNames[1]];
    const mem = e[panicNames[2]], off = e[panicNames[3]], len = e[panicNames[4]];
    assert.strictEqual(call.length, 2);
    assert.strictEqual(mem.buffer.byteLength, 65536);
    assert.strictEqual(off.value, 9 + expected.length);
    assert.strictEqual(c.value, 0); assert.strictEqual(s.value, 0); assert.strictEqual(len.value, 0);
    const bytes = new Uint8Array(mem.buffer);
    assert.deepStrictEqual(Buffer.from(bytes.slice(8, off.value)), Buffer.alloc(expected.length + 1));
    assert.strictEqual(bytes[off.value], 0);
    let panicSite;
    for (const [a,b,fail] of [[1000n,0n,true],[1000n,4n,false],
        [-9223372036854775808n,-1n,true],[1000n,4n,false]]) {
        assert.strictEqual(call(a,b), fail ? 0n : 250n);
        assert.strictEqual(c.value, fail ? 1 : 0);
        if (fail) {
            assert.ok(s.value > 0); if (panicSite === undefined) panicSite = s.value;
            assert.strictEqual(s.value, panicSite); assert.strictEqual(len.value, expected.length);
            assert.deepStrictEqual(Buffer.from(bytes.slice(off.value, off.value + len.value)), expected);
        } else { assert.strictEqual(s.value, 0); assert.strictEqual(len.value, 0); }
        assert.strictEqual(bytes[off.value + len.value], 0);
    }
    console.log(`panic ${path} bytes=${expected.length} site=${panicSite} recovered=250`);
}
if (process.argv[7] !== '-') {
    const wat = fs.readFileSync(process.argv[7], 'utf8');
    assert.ok(wat.includes('(memory $0 1 1)'));
    assert.ok(!wat.includes('(data ') && !wat.includes('.load'));
    const matches = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
    const funcs = new Map(matches.map((m,i) => [m[1], wat.slice(m.index,
        i + 1 < matches.length ? matches[i+1].index : wat.length)]));
    const wrapperId = wat.match(/\(export "sol\.e1\.[^"]+" \(func \$(\d+)\)\)/)[1];
    const wrapper = funcs.get(wrapperId).replace(/\s+/g, '');
    const calleeId = wrapper.match(/\(call\$(\d+)/)[1];
    const callee = funcs.get(calleeId);
    assert.ok(wrapper.indexOf('(global.set$global$0(i32.const0))') < wrapper.indexOf('(call$'));
    assert.ok(wrapper.includes('(global.set$global$1(i32.const0))'));
    assert.ok(wrapper.includes('(global.set$global$3(i32.const0))'));
    assert.ok(wrapper.includes('(i32.store8(i32.const31)(i32.const0))'));
    for (const reset of ['(global.set$global$1', '(global.set$global$3', '(i32.store8'])
        assert.ok(wrapper.indexOf(reset) < wrapper.indexOf('(call$'));
    const blocks = new Map();
    for (const part of callee.split('   (if\n    (i32.eq\n').slice(1)) {
        const h = part.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
        assert.ok(h); blocks.set(Number(h[2]), part.replace(/\s+/g, ''));
    }
    assert.strictEqual(blocks.size, 3);
    assert.ok(blocks.get(0).includes('(i64.gt_s'));
    assert.ok(blocks.get(0).includes('(i32.const1))(br$label)'));
    assert.ok(blocks.get(0).includes('(i32.const2))(br$label)'));
    assert.ok(!blocks.get(0).includes('(i64.div_s') && !blocks.get(0).includes('(i64.store'));
    assert.ok(blocks.get(1).includes('(i64.div_s'));
    assert.ok(!blocks.get(1).includes('(i64.store') && !blocks.get(1).includes('(i32.store8'));
    assert.ok(!blocks.get(2).includes('(i64.div_s'));
    assert.ok(blocks.get(2).includes('(i64.storealign=1(i32.const31)(i64.const8461454955145424501))'));
    assert.ok(blocks.get(2).includes('(i32.store8(i32.const53)(i32.const0))'));
    assert.ok(blocks.get(2).includes('(global.set$global$3(i32.const22))'));
    assert.ok(blocks.get(2).includes('(global.set$global$0(i32.const1))'));
    assert.ok(blocks.get(2).includes('(global.set$global$1(i32.const3))'));
    assert.ok(blocks.get(2).includes('(return(i64.const0))'));
    console.log('WAT wrapper reset; guard branches to division=1 and packet=2; constant stores into packet 31..54');
}
]=])
    set(node_command "$ENV{SOL_TEST_NODE_COMMAND}")
    file(WRITE "${TEST_DIR}/account_inout.js" [=[
const fs = require('fs'), assert = require('assert');
const bytes = fs.readFileSync(process.argv[2]);
const module_ = new WebAssembly.Module(bytes);
assert.deepStrictEqual(WebAssembly.Module.imports(module_), []);
const exports_ = WebAssembly.Module.exports(module_);
assert.strictEqual(exports_.length, 3);
const functions = exports_.filter(e => e.kind === 'function');
assert.strictEqual(functions.length, 1);
assert.strictEqual(exports_.filter(e => e.kind === 'global').length, 2);
const instance = new WebAssembly.Instance(module_);
const run = instance.exports[functions[0].name];
assert.strictEqual(run.length, 1);
const code = instance.exports['sol.p42.failure_code.unstable'];
const site = instance.exports['sol.p42.failure_site.unstable'];
for (const [input, value, c, s] of [
    [9n,10n,0,0], [10n,11n,0,0], [0n,0n,13,4],
    [1n,0n,14,5], [9223372036854775807n,0n,2,6], [9n,10n,0,0]]) {
    assert.strictEqual(run(input), value);
    assert.strictEqual(code.value, c);
    assert.strictEqual(site.value, s);
    console.log(`${input}->${value}/${c}/${s}`);
}
const variantModule = new WebAssembly.Module(fs.readFileSync(process.argv[4]));
const variantExports = WebAssembly.Module.exports(variantModule).filter(e => e.kind === 'function');
assert.strictEqual(variantExports.length, 1);
const variant = new WebAssembly.Instance(variantModule).exports;
assert.strictEqual(variant[variantExports[0].name](9n), 11n);
assert.strictEqual(variant['sol.p42.failure_code.unstable'].value, 0);
assert.strictEqual(variant[variantExports[0].name](8n), 0n);
assert.strictEqual(variant['sol.p42.failure_code.unstable'].value, 14);
console.log('variant 9->11, 8->ensure failure');
if (process.argv[3] !== '-') {
    const wat = fs.readFileSync(process.argv[3], 'utf8');
    const matches = [...wat.matchAll(/^ \(func \$(\d+) /gm)];
    const funcs = new Map(matches.map((m,i) => [m[1], wat.slice(m.index,
        i + 1 < matches.length ? matches[i+1].index : wat.length)]));
    const exported = wat.match(/\(export "[^"]+" \(func \$(\d+)\)\)/)[1];
    const wrapper = funcs.get(exported);
    const callerId = wrapper.match(/\(call \$(\d+)/)[1];
    const callerText = funcs.get(callerId);
    const helperId = callerText.match(/\(call \$(\d+)/)[1];
    const helperText = funcs.get(helperId);
    assert.ok(wrapper && callerText && helperText && callerId !== helperId);
    function blocks(text) {
        const result = new Map(); let pc;
        for (const section of text.split('   (if\n    (i32.eq\n').slice(1)) {
            const h = section.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
            assert.ok(h);
            if (pc === undefined) pc = h[1];
            assert.strictEqual(h[1], pc);
            result.set(Number(h[2]), section.replace(/\s+/g, ''));
        }
        return {result, pc};
    }
    function subtree(text, start) {
        assert.ok(start >= 0 && text[start] === '(');
        let depth = 0;
        for (let i = start; i < text.length; ++i) {
            if (text[i] === '(') ++depth;
            if (text[i] === ')' && --depth === 0) return text.slice(start, i + 1);
        }
        throw new Error('unclosed WAT subtree');
    }
    const c = blocks(callerText), h = blocks(helperText);
    assert.strictEqual(c.result.size, 3); assert.strictEqual(h.result.size, 8);
    const ce = c.result.get(0), resume = c.result.get(1), success = c.result.get(2);
    const invoke = ce.match(new RegExp(`\\(local.set\\$(\\d+)\\(call\\$${helperId}\\(local.get\\$(\\d+)\\)\\)\\)`));
    assert.ok(invoke);
    const scratch = invoke[1], balance = invoke[2];
    const callerFormal = ce.match(/\(local.set\$(\d+)\(local.get\$0\)\)/)[1];
    const inputCopy = ce.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${callerFormal}\\)\\)`))[1];
    const initialization = `(local.set$${balance}(local.get$${inputCopy}))`;
    assert.ok(ce.indexOf(initialization) >= 0 && ce.indexOf(initialization) < ce.indexOf(invoke[0]));
    const commit = ce.match(new RegExp(`\\(local.set\\$${balance}\\(local.get\\$${scratch}\\)\\)\\(local.set\\$(\\d+)\\(i32.const1\\)\\)`));
    assert.ok(commit); const init = commit[1];
    assert.strictEqual((callerText.match(new RegExp(`\\(local.set \\$${balance}(?!\\d)`, 'g')) || []).length, 2);
    const packet = subtree(ce, ce.indexOf('(if(i32.ne(global.get$global$0)(i32.const0))'));
    const then = subtree(packet, packet.indexOf('(then'));
    const otherwise = subtree(packet, packet.indexOf('(else'));
    assert.ok(then.includes(`(local.set$${c.pc}(i32.const1))(br$label)`));
    for (const bad of [`(local.set$${balance}(`, `(local.set$${init}(i32.const1))`, '(global.set'])
        assert.ok(!then.includes(bad) && !resume.includes(bad));
    assert.ok(resume.includes('(return(i64.const0))'));
    assert.ok(otherwise.includes(commit[0]));
    const unit = otherwise.match(/\(local.set\$(\d+)\(i64.const0\)\)/);
    assert.ok(unit && unit[1] !== balance && unit[1] !== scratch);
    assert.ok(otherwise.indexOf(commit[0]) < otherwise.indexOf(unit[0]));
    assert.ok(otherwise.includes(`(local.set$${scratch}(local.get$${unit[1]}))`));
    assert.ok(otherwise.includes(`(local.set$${c.pc}(i32.const2))(br$label)`));
    assert.ok(success.includes(`(local.get$${balance})`) && success.includes('(return(local.get$'));
    const he = h.result.get(0), post = h.result.get(1), body = h.result.get(2), final = h.result.get(5);
    const formalInit = he.match(/\(local.set\$(\d+)\(local.get\$0\)\)\(local.set\$(\d+)\(i32.const1\)\)/);
    assert.ok(formalInit);
    const formal = formalInit[1], formalLive = formalInit[2];
    assert.ok(he.includes(`(i64.gt_s(local.get$${formal})(i64.const0))`));
    assert.ok(he.includes(`(local.set$${h.pc}(i32.const2))(br$label)`));
    assert.ok(he.includes(`(i32.const13)`));
    assert.ok(he.includes(`(local.set$${h.pc}(i32.const3))(br$label)`));
    assert.ok(post.includes(`(i64.ge_s(local.get$${formal})(i64.const10))`));
    assert.ok(post.includes(`(local.set$${h.pc}(i32.const5))(br$label)`));
    assert.ok(post.includes(`(i32.const14)`));
    assert.ok(post.includes(`(local.set$${h.pc}(i32.const6))(br$label)`));
    const capture = final.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${formal}\\)\\)`));
    assert.ok(capture); const payload = capture[1];
    assert.ok(final.includes(`(return(local.get$${payload}))`));
    assert.ok(final.indexOf(capture[0]) < final.indexOf(`(local.set$${formalLive}(i32.const0))`));
    for (const n of [0,1,2,3,4,6,7])
        assert.ok(!h.result.get(n).includes(capture[0]));
    const sum = body.match(/\(local.set\$(\d+)\(i64.add\(local.get\$(\d+)\)\(local.get\$(\d+)\)\)\)/);
    assert.ok(sum);
    assert.ok(body.includes(`(local.set$${sum[2]}(local.get$${formal}))`));
    assert.ok(body.includes(`(local.set$${sum[3]}(i64.const1))`));
    assert.ok(body.includes(`(local.set$${formal}(local.get$${sum[1]}))`));
    assert.ok(body.indexOf('(i32.const2)') < body.indexOf(`(local.set$${formal}(local.get$${sum[1]}))`));
    assert.ok(body.includes('(return(i64.const0))'));
    assert.ok(body.includes(`(local.set$${h.pc}(i32.const1))(br$label)`));
    for (const n of [3,4,6,7]) assert.ok(h.result.get(n).includes('(return(i64.const0))'));
    console.log(`WAT caller=${callerId} pc=${c.pc} balance=${balance} init=${init} scratch=${scratch} resume=1; helper=${helperId} pc=${h.pc} formal=${formal} payload=${payload} pre=0 body=2 post=1 return=5`);
}
]=])
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(inout_wat "${TEST_DIR}/account_inout.wat")
    else()
        set(inout_wat "-")
    endif()
    execute_process(COMMAND ${node_command} "${TEST_DIR}/account_inout.js"
        "${TEST_DIR}/account_inout.wasm" "${inout_wat}" "${TEST_DIR}/account_inout_variant.wasm"
        RESULT_VARIABLE node_result OUTPUT_VARIABLE node_out ERROR_VARIABLE node_err)
    file(WRITE "${TEST_DIR}/account_inout_node.stdout" "${node_out}")
    file(WRITE "${TEST_DIR}/account_inout_node.stderr" "${node_err}")
    message(STATUS "account inout Node/WAT:\n${node_out}")
    if(NOT "${node_result}" STREQUAL "0")
        message(FATAL_ERROR "account inout Node/WAT failed: ${node_result} ${node_out} ${node_err}")
    endif()
    execute_process(COMMAND ${node_command} "${TEST_DIR}/price.js" "${TEST_DIR}/price.wasm"
        "${TEST_DIR}/unit_price_panic.wasm" "${TEST_DIR}/panic_empty.wasm"
        "${TEST_DIR}/panic_escaped.wasm" "${TEST_DIR}/panic_191.wasm" "${panic_wat}"
        RESULT_VARIABLE node_result OUTPUT_VARIABLE node_out ERROR_VARIABLE node_err)
    file(WRITE "${TEST_DIR}/node.stdout" "${node_out}")
    file(WRITE "${TEST_DIR}/node.stderr" "${node_err}")
    file(WRITE "${TEST_DIR}/node.exit" "${node_result}\n")
    message(STATUS "price Node output:\n${node_out}price scratch: ${TEST_DIR}")
    if(NOT "${node_result}" STREQUAL "0")
        message(FATAL_ERROR "price Node failed: ${node_result} ${node_out} ${node_err}")
    endif()
    file(WRITE "${TEST_DIR}/checked_price.js" [=[
const fs = require('fs');
const assert = require('assert');
const module_ = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
assert.strictEqual(WebAssembly.Module.imports(module_).length, 0);
const functions = WebAssembly.Module.exports(module_).filter(e => e.kind === 'function');
assert.strictEqual(functions.length, 1);
const instance = new WebAssembly.Instance(module_);
const run = instance.exports[functions[0].name];
const code = instance.exports['sol.p42.failure_code.unstable'];
const site = instance.exports['sol.p42.failure_site.unstable'];
assert.strictEqual(run.length, 2);
assert.strictEqual(run(-9223372036854775808n, -1n), 0n);
assert.strictEqual(code.value, 13);
assert.notStrictEqual(site.value, 0);
const failureSite = site.value;
console.log(`rejected: ${code.value}/${site.value}`);
assert.strictEqual(run(125n, 4n), 500n);
assert.strictEqual(code.value, 0);
assert.strictEqual(site.value, 0);
console.log('accepted: 500/0/0');
assert.strictEqual(run(125n, -1n), 0n);
assert.strictEqual(code.value, 13);
assert.strictEqual(site.value, failureSite);
assert.strictEqual(run(-125n, 4n), -500n);
assert.strictEqual(code.value, 0);
assert.strictEqual(site.value, 0);
console.log('mixed signs: rejected, accepted -500/0/0');
]=])
    execute_process(COMMAND ${node_command} "${TEST_DIR}/checked_price.js" "${TEST_DIR}/checked_price.wasm"
        RESULT_VARIABLE checked_node_result OUTPUT_VARIABLE checked_node_out ERROR_VARIABLE checked_node_err)
    file(WRITE "${TEST_DIR}/checked_node.stdout" "${checked_node_out}")
    file(WRITE "${TEST_DIR}/checked_node.stderr" "${checked_node_err}")
    message(STATUS "checked price Node output:\n${checked_node_out}checked price scratch: ${TEST_DIR}")
    if(NOT "${checked_node_result}" STREQUAL "0")
        message(FATAL_ERROR "checked price Node failed: ${checked_node_result} ${checked_node_out} ${checked_node_err}")
    endif()
    file(WRITE "${TEST_DIR}/withdrawal.js" [=[
const fs = require('fs');
const assert = require('assert');
function load(path) {
    const module_ = new WebAssembly.Module(fs.readFileSync(path));
    assert.strictEqual(WebAssembly.Module.imports(module_).length, 0);
    const functions = WebAssembly.Module.exports(module_).filter(e => e.kind === 'function');
    assert.strictEqual(functions.length, 1);
    const instance = new WebAssembly.Instance(module_);
    const run = instance.exports[functions[0].name];
    assert.strictEqual(run.length, 2);
    return {run, code: instance.exports['sol.p42.failure_code.unstable'],
        site: instance.exports['sol.p42.failure_site.unstable']};
}
const {run, code, site} = load(process.argv[2]);
assert.strictEqual(run(100n, 125n), 0n);
assert.strictEqual(code.value, 13);
assert.notStrictEqual(site.value, 0);
const failureSite = site.value;
assert.strictEqual(run(-1n, 1n), 0n);
assert.strictEqual(code.value, 13);
assert.strictEqual(site.value, failureSite);
console.log(`rejected twice: 13/${failureSite}`);
assert.strictEqual(run(125n, 125n), 0n);
assert.strictEqual(code.value, 0);
assert.strictEqual(site.value, 0);
assert.strictEqual(run(500n, 125n), 375n);
assert.strictEqual(code.value, 0);
assert.strictEqual(site.value, 0);
console.log('accepted: 0/0/0, 375/0/0');
const reversed = load(process.argv[3]);
assert.strictEqual(reversed.run(100n, 125n), -25n);
assert.strictEqual(reversed.code.value, 0);
assert.strictEqual(reversed.site.value, 0);
assert.strictEqual(reversed.run(125n, 100n), 0n);
assert.strictEqual(reversed.code.value, 13);
assert.notStrictEqual(reversed.site.value, 0);
console.log('reversed operands: accepted -25, rejected');
const duration = load(process.argv[4]);
assert.strictEqual(duration.run(100n, 100n), 0n);
assert.strictEqual(duration.code.value, 13);
assert.ok(duration.site.value > 0);
const durationSite = duration.site.value;
assert.strictEqual(duration.run(120n, 100n), 0n);
assert.strictEqual(duration.code.value, 13);
assert.strictEqual(duration.site.value, durationSite);
assert.strictEqual(duration.run(-10n, 20n), 30n);
assert.strictEqual(duration.code.value, 0);
assert.strictEqual(duration.site.value, 0);
assert.strictEqual(duration.run(100n, 160n), 60n);
assert.strictEqual(duration.code.value, 0);
assert.strictEqual(duration.site.value, 0);
console.log(`duration: rejected twice 13/${durationSite}; accepted 30, 60`);
const literal = load(process.argv[5]);
assert.strictEqual(literal.run(0n, 5n), 0n);
assert.strictEqual(literal.code.value, 13);
assert.ok(literal.site.value > 0);
const literalSite = literal.site.value;
assert.strictEqual(literal.run(0n, -1n), 0n);
assert.strictEqual(literal.code.value, 13);
assert.strictEqual(literal.site.value, literalSite);
assert.strictEqual(literal.run(0n, 6n), 6n);
assert.strictEqual(literal.code.value, 0);
assert.strictEqual(literal.site.value, 0);
console.log(`strict literal: rejected twice 13/${literalSite}; accepted 6`);
const and = load(process.argv[6]);
let andSite = 0;
for (const withdrawal of [-10n, 0n, 125n]) {
    assert.strictEqual(and.run(100n, withdrawal), 0n);
    assert.strictEqual(and.code.value, 13);
    assert.ok(and.site.value > 0);
    if (withdrawal === -10n) andSite = and.site.value;
    else assert.strictEqual(and.site.value, andSite);
}
assert.strictEqual(and.run(125n, 125n), 0n);
assert.strictEqual(and.code.value, 0);
assert.strictEqual(and.site.value, 0);
assert.strictEqual(and.run(500n, 125n), 375n);
assert.strictEqual(and.code.value, 0);
assert.strictEqual(and.site.value, 0);
console.log(`AND: rejected three 13/${andSite}; accepted 0, 375`);
const discount = load(process.argv[7]);
assert.strictEqual(discount.run(5000n, 6n), 0n);
assert.strictEqual(discount.code.value, 13);
assert.ok(discount.site.value > 0);
const discountSite = discount.site.value;
for (const [subtotal, loyalty, expected] of
    [[10000n, 0n, 9000n], [5000n, 12n, 4500n], [12000n, 24n, 10800n]]) {
    assert.strictEqual(discount.run(subtotal, loyalty), expected);
    assert.strictEqual(discount.code.value, 0);
    assert.strictEqual(discount.site.value, 0);
}
console.log(`OR: rejected 13/${discountSite}; accepted 9000, 4500, 10800`);
const invoice = load(process.argv[8]);
assert.strictEqual(invoice.run(100n, 125n), 0n);
assert.strictEqual(invoice.code.value, 14);
assert.ok(invoice.site.value > 0);
const ensureSite = invoice.site.value;
assert.strictEqual(invoice.run(100n, 100n), 0n);
assert.strictEqual(invoice.code.value, 0);
assert.strictEqual(invoice.site.value, 0);
assert.strictEqual(invoice.run(-9223372036854775808n, 1n), 0n);
assert.strictEqual(invoice.code.value, 2);
assert.ok(invoice.site.value > 0);
assert.notStrictEqual(invoice.site.value, ensureSite);
const arithmeticSite = invoice.site.value;
assert.strictEqual(invoice.run(500n, 125n), 375n);
assert.strictEqual(invoice.code.value, 0);
assert.strictEqual(invoice.site.value, 0);
console.log(`invoice: ensure 14/${ensureSite}, zero 0/0, overflow 2/${arithmeticSite}, success 375/0/0`);
const composed = load(process.argv[9]);
assert.strictEqual(composed.run(-9223372036854775808n, 1n), 0n);
assert.strictEqual(composed.code.value, 13);
assert.ok(composed.site.value > 0);
const preSite = composed.site.value;
assert.strictEqual(composed.run(100n, 125n), 0n);
assert.strictEqual(composed.code.value, 14);
assert.ok(composed.site.value > 0);
const postSite = composed.site.value;
assert.notStrictEqual(preSite, postSite);
assert.strictEqual(composed.run(9223372036854775807n, -1n), 0n);
assert.strictEqual(composed.code.value, 2);
assert.ok(composed.site.value > 0);
const composedArithmeticSite = composed.site.value;
assert.notStrictEqual(composedArithmeticSite, preSite);
assert.notStrictEqual(composedArithmeticSite, postSite);
assert.strictEqual(composed.run(100n, 100n), 0n);
assert.strictEqual(composed.code.value, 0);
assert.strictEqual(composed.site.value, 0);
assert.strictEqual(composed.run(500n, 125n), 375n);
assert.strictEqual(composed.code.value, 0);
assert.strictEqual(composed.site.value, 0);
console.log(`composed: require 13/${preSite}, ensure 14/${postSite}, overflow 2/${composedArithmeticSite}, zero 0/0, success 375/0/0`);
const helperInvoice = load(process.argv[10]);
assert.strictEqual(helperInvoice.run(-9223372036854775808n, 1n), 0n);
assert.strictEqual(helperInvoice.code.value, 13);
assert.ok(helperInvoice.site.value > 0);
const helperPre = helperInvoice.site.value;
assert.strictEqual(helperInvoice.run(100n, 125n), 0n);
assert.strictEqual(helperInvoice.code.value, 14);
assert.ok(helperInvoice.site.value > 0);
const helperPost = helperInvoice.site.value;
assert.notStrictEqual(helperPre, helperPost);
assert.strictEqual(helperInvoice.run(9223372036854775807n, -1n), 0n);
assert.strictEqual(helperInvoice.code.value, 2);
assert.ok(helperInvoice.site.value > 0);
const helperOverflow = helperInvoice.site.value;
assert.notStrictEqual(helperOverflow, helperPre);
assert.notStrictEqual(helperOverflow, helperPost);
assert.strictEqual(helperInvoice.run(500n, 125n), 375n);
assert.strictEqual(helperInvoice.code.value, 0);
assert.strictEqual(helperInvoice.site.value, 0);
console.log(`helper invoice: require 13/${helperPre}, ensure 14/${helperPost}, overflow 2/${helperOverflow}, success 375/0/0`);
const account = load(process.argv[11]);
assert.strictEqual(account.run(500n, -25n), 0n);
assert.strictEqual(account.code.value, 14);
assert.ok(account.site.value > 0);
const accountPost = account.site.value;
assert.strictEqual(account.run(500n, 0n), 500n);
assert.strictEqual(account.code.value, 0);
assert.strictEqual(account.site.value, 0);
assert.strictEqual(account.run(9223372036854775807n, 1n), 0n);
assert.strictEqual(account.code.value, 2);
assert.ok(account.site.value > 0);
const accountOverflow = account.site.value;
assert.notStrictEqual(accountOverflow, accountPost);
assert.strictEqual(account.run(500n, 125n), 625n);
assert.strictEqual(account.code.value, 0);
assert.strictEqual(account.site.value, 0);
console.log(`account credit: ensure 14/${accountPost}, zero 500/0/0, overflow 2/${accountOverflow}, success 625/0/0`);
const guardedAccount = load(process.argv[14]);
const guardedSites = [];
for (const [a, b, value, expectedCode] of [
    [-9223372036854775808n, -1n, 0n, 13],
    [500n, -25n, 0n, 14],
    [9223372036854775807n, 1n, 0n, 2],
    [500n, 125n, 625n, 0]]) {
    assert.strictEqual(guardedAccount.run(a, b), value);
    assert.strictEqual(guardedAccount.code.value, expectedCode);
    if (expectedCode) {
        assert.ok(guardedAccount.site.value > 0);
        guardedSites.push(guardedAccount.site.value);
    } else assert.strictEqual(guardedAccount.site.value, 0);
    console.log(`requires-old: ${value}/${guardedAccount.code.value}/${guardedAccount.site.value}`);
}
assert.strictEqual(new Set(guardedSites).size, 3);
const compound = load(process.argv[16]);
let compoundPre = 0, compoundPost = 0;
for (const [a, b, value, expectedCode] of [
    [-9223372036854775808n, 1n, 0n, 13],
    [0n, -9223372036854775808n, 0n, 13],
    [100n, 125n, 0n, 14],
    [100n, 100n, 0n, 0],
    [500n, 125n, 375n, 0]]) {
    assert.strictEqual(compound.run(a, b), value);
    assert.strictEqual(compound.code.value, expectedCode);
    if (expectedCode === 13) {
        assert.ok(compound.site.value > 0);
        if (compoundPre) assert.strictEqual(compound.site.value, compoundPre);
        else compoundPre = compound.site.value;
    } else if (expectedCode === 14) {
        compoundPost = compound.site.value;
        assert.ok(compoundPost > 0);
        assert.notStrictEqual(compoundPost, compoundPre);
    } else assert.strictEqual(compound.site.value, 0);
    console.log(`mixed compound: ${value}/${compound.code.value}/${compound.site.value}`);
}
if (process.argv[17] !== '-') {
    const wat = fs.readFileSync(process.argv[17], 'utf8');
    const {flat, image, phase, functions} = require('./contract_wat');
    const {pc, blocks: raw} = image(functions(wat).caller);
    phase(raw.get(0), pc).lazy('(i64.ge_s(local.get$0)', '(i64.ge_s(local.get$1)', true);
    const blocks = new Map([...raw].map(([id, code]) => [id, flat(code)]));
    assert.strictEqual(blocks.size, 8);
    const entry = blocks.get(0), post = blocks.get(1), body = blocks.get(2);
    assert.ok(entry.includes(`(then(local.set$${pc}(i32.const2))(br$label))(else`));
    assert.ok(entry.includes(`(i32.const13)`));
    assert.ok(entry.includes(`(local.set$${pc}(i32.const3))(br$label)`));
    const first = entry.match(/\(local.set\$(\d+)\(local.get\$0\)\)/)[1];
    const second = entry.match(/\(local.set\$(\d+)\(local.get\$1\)\)/)[1];
    const left = body.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${first}\\)\\)`))[1];
    const right = body.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${second}\\)\\)`))[1];
    const result = body.match(new RegExp(`\\(local.set\\$(\\d+)\\(i64.sub\\(local.get\\$${left}\\)\\(local.get\\$${right}\\)\\)\\)`))[1];
    const transfer = body.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${result}\\)\\)`))[1];
    const epilogue = body.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${transfer}\\)\\)`))[1];
    assert.ok(body.includes(`(local.set$${pc}(i32.const1))(br$label)`));
    assert.ok(post.includes(`(i64.ge_s(local.get$${epilogue})(i64.const0))`));
    assert.ok(post.includes(`(local.set$${pc}(i32.const5))(br$label)`));
    assert.ok(post.includes(`(i32.const14)`));
    assert.ok(post.includes(`(local.set$${pc}(i32.const6))(br$label)`));
    const returned = post.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${epilogue}\\)\\)`))[1];
    const final = post.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${returned}\\)\\)`))[1];
    assert.ok(blocks.get(5).includes(`(return(local.get$${final}))`));
    for (const n of [3, 4, 6, 7]) assert.ok(blocks.get(n).includes('(return(i64.const0))'));
    console.log(`mixed compound WAT: pc ${pc}; pre true 2, false 3; subtraction ${result} -> post ${epilogue}; post true 5, false 6`);
}
if (process.argv[15] !== '-') {
    const wat = fs.readFileSync(process.argv[15], 'utf8');
    const sections = wat.split('   (if\n    (i32.eq\n');
    const blocks = new Map();
    let pc;
    for (const section of sections.slice(1)) {
        const header = section.match(/^\s*\(local.get \$(\d+)\)\s*\(i32.const (\d+)\)/);
        assert.ok(header);
        if (pc === undefined) pc = header[1];
        assert.strictEqual(header[1], pc);
        blocks.set(Number(header[2]), section);
    }
    assert.strictEqual(blocks.size, 8);
    const flat = n => blocks.get(n).replace(/\s+/g, '');
    const entry = flat(0), capture = flat(2);
    const formal = entry.match(/\(local.set\$(\d+)\(local.get\$0\)\)/)[1];
    const snapshot = capture.match(new RegExp(`\\(local.set\\$(\\d+)\\(local.get\\$${formal}\\)\\)`))[1];
    assert.notStrictEqual(snapshot, formal);
    assert.ok(entry.includes('(i64.ge_s(local.get$0)')
        && entry.includes(`(then(local.set$${pc}(i32.const2))(br$label))(else`));
    assert.ok(entry.includes(`(local.set$${pc}(i32.const3))(br$label)`));
    assert.ok(!entry.includes(`local.set$${snapshot}`));
    for (const n of [3, 4]) {
        assert.ok(!flat(n).includes(`(local.get$${snapshot})`));
        assert.ok(!flat(n).includes(`(local.set$${snapshot}(`));
    }
    assert.ok(flat(1).includes(`(local.get$${snapshot})`));
    assert.ok(flat(1).includes(`(local.set$${pc}(i32.const5))(br$label)`));
    assert.ok(flat(1).includes(`(local.set$${pc}(i32.const6))(br$label)`));
    assert.ok(capture.includes(`(local.set$${pc}(i32.const1))(br$label)`));
    for (const n of [2, 5, 6, 7])
        assert.ok(flat(n).includes(`(local.set$${snapshot}(i64.const0))`));
    assert.strictEqual((wat.match(new RegExp(`\\(local.set \\$${snapshot}\\s*\\(i64.const 0\\)`, 'g')) || []).length, 4);
    console.log(`requires-old WAT: pc ${pc}; success 2 capture ${snapshot}; violation 3 and resume 4 do not touch it; postcapture exits clear it`);
}
const unitPrice = load(process.argv[12]);
assert.strictEqual(unitPrice.run(1000n, 0n), 0n);
assert.strictEqual(unitPrice.code.value, 12);
assert.ok(unitPrice.site.value > 0);
const guardSite = unitPrice.site.value;
assert.strictEqual(unitPrice.run(1000n, -1n), 0n);
assert.strictEqual(unitPrice.code.value, 12);
assert.strictEqual(unitPrice.site.value, guardSite);
assert.strictEqual(unitPrice.run(1000n, 4n), 250n);
assert.strictEqual(unitPrice.code.value, 0);
assert.strictEqual(unitPrice.site.value, 0);
console.log(`unit price: guarded 12/${guardSite} twice, success 250/0/0`);
const sharedInvoice = load(process.argv[13]);
for (const [subtotal, discount, expected] of [[7200n, 500n, 6700n], [5600n, 200n, 5400n]]) {
    sharedInvoice.code.value = 7; sharedInvoice.site.value = 9;
    const result = sharedInvoice.run(subtotal, discount);
    assert.strictEqual(result, expected);
    assert.strictEqual(sharedInvoice.code.value, 0);
    assert.strictEqual(sharedInvoice.site.value, 0);
    console.log(`shared invoice: ${result}/0/0`);
}
]=])
    if(DEFINED ENV{SOL_TEST_WASM_DIS} AND NOT "$ENV{SOL_TEST_WASM_DIS}" STREQUAL "")
        set(requires_old_wat "${TEST_DIR}/requires_old.wat")
        set(mixed_compound_wat "${TEST_DIR}/mixed_compound.wat")
    else()
        set(requires_old_wat "-")
        set(mixed_compound_wat "-")
    endif()
    execute_process(COMMAND ${node_command} "${TEST_DIR}/withdrawal.js"
        "${TEST_DIR}/withdrawal.wasm" "${TEST_DIR}/reversed_withdrawal.wasm"
        "${TEST_DIR}/duration.wasm" "${TEST_DIR}/strict_literal.wasm"
        "${TEST_DIR}/and_withdrawal.wasm"
        "${TEST_DIR}/discount.wasm"
        "${TEST_DIR}/invoice.wasm"
        "${TEST_DIR}/mixed_contracts.wasm"
        "${TEST_DIR}/helper_invoice.wasm"
        "${TEST_DIR}/account_credit.wasm"
        "${TEST_DIR}/unit_price_guard.wasm"
        "${TEST_DIR}/shared_invoice.wasm"
         "${TEST_DIR}/requires_old.wasm"
         "${requires_old_wat}"
         "${TEST_DIR}/mixed_compound.wasm"
         "${mixed_compound_wat}"
        RESULT_VARIABLE withdrawal_node_result OUTPUT_VARIABLE withdrawal_node_out
        ERROR_VARIABLE withdrawal_node_err)
    file(WRITE "${TEST_DIR}/withdrawal_node.stdout" "${withdrawal_node_out}")
    file(WRITE "${TEST_DIR}/withdrawal_node.stderr" "${withdrawal_node_err}")
    message(STATUS "withdrawal Node output:\n${withdrawal_node_out}withdrawal scratch: ${TEST_DIR}")
    if(NOT "${withdrawal_node_result}" STREQUAL "0")
        message(FATAL_ERROR "withdrawal Node failed: ${withdrawal_node_result} ${withdrawal_node_out} ${withdrawal_node_err}")
    endif()
endif()

run_case(success 0 "${valid}" -o "${output}")
if(NOT EXISTS "${output}")
    message(FATAL_ERROR "successful compile did not create output")
endif()
file(READ "${output}" magic OFFSET 0 LIMIT 8 HEX)
if(NOT magic STREQUAL "0061736d01000000")
    message(FATAL_ERROR "invalid Wasm header: ${magic}")
endif()
run_case(cyclic 0 "${cycle}" -o "${TEST_DIR}/cyclic.wasm")
run_case(missing_entry 1 "${no_entry}" -o "${TEST_DIR}/missing.wasm")
if(NOT missing_entry_error MATCHES "requires @entry returning Int64 with zero parameters or one or two owned Int64 parameters"
    OR EXISTS "${TEST_DIR}/missing.wasm")
    message(FATAL_ERROR "entry rejection mismatch: ${missing_entry_error}")
endif()

file(MAKE_DIRECTORY "${TEST_DIR}/capability")
file(COPY "${FIXTURE_DIR}/../run_cli/arguments.sol" DESTINATION "${TEST_DIR}/capability")
run_case(capability 1 "${TEST_DIR}/capability" -o "${TEST_DIR}/capability.wasm")
if(NOT capability_error MATCHES "requires @entry returning Int64 with zero parameters or one or two owned Int64 parameters"
    OR EXISTS "${TEST_DIR}/capability.wasm")
    message(FATAL_ERROR "capability entry rejection mismatch: ${capability_error}")
endif()
foreach(shape IN ITEMS bool borrowed three second_bool second_borrowed unit)
    file(MAKE_DIRECTORY "${TEST_DIR}/${shape}")
    if(shape STREQUAL "bool")
        set(params "n: Bool")
    elseif(shape STREQUAL "borrowed")
        set(params "n: borrow Int64")
    elseif(shape STREQUAL "three")
        set(params "n: Int64, m: Int64, p: Int64")
    elseif(shape STREQUAL "second_bool")
        set(params "n: Int64, m: Bool")
    elseif(shape STREQUAL "second_borrowed")
        set(params "n: Int64, m: borrow Int64")
    else()
        set(params "n: Int64, m: Int64")
    endif()
    set(result_type "Int64")
    set(body "return 1")
    if(shape STREQUAL "unit")
        set(result_type "()")
        set(body "")
    endif()
    file(WRITE "${TEST_DIR}/${shape}/main.sol"
        "module example.${shape}\n@entry\npublic function launch(${params}) -> ${result_type} effects { pure } { ${body} }\n")
    run_case(${shape} 1 "${TEST_DIR}/${shape}" -o "${TEST_DIR}/${shape}.wasm")
    if(NOT ${shape}_error MATCHES "SOL-ENTRY-003" OR EXISTS "${TEST_DIR}/${shape}.wasm")
        message(FATAL_ERROR "${shape} rejection mismatch: ${${shape}_error}")
    endif()
endforeach()
file(MAKE_DIRECTORY "${TEST_DIR}/second_capability")
file(READ "${FIXTURE_DIR}/../run_cli/arguments.sol" mixed_source)
string(REPLACE "launch(arguments: capability Arguments)"
    "launch(n: Int64, arguments: capability Arguments)" mixed_source "${mixed_source}")
file(WRITE "${TEST_DIR}/second_capability/main.sol" "${mixed_source}")
run_case(second_capability 1 "${TEST_DIR}/second_capability" -o "${TEST_DIR}/second_capability.wasm")
if(NOT second_capability_error MATCHES "SOL-ENTRY-003" OR EXISTS "${TEST_DIR}/second_capability.wasm")
    message(FATAL_ERROR "second capability rejection mismatch: ${second_capability_error}")
endif()

set(sentinel "${TEST_DIR}/sentinel.wasm")
file(WRITE "${sentinel}" "sentinel content\n")
file(SHA256 "${sentinel}" before)
run_case(existing 1 "${valid}" -o "${sentinel}")
if(NOT existing_error MATCHES "output already exists")
    message(FATAL_ERROR "existing output diagnostic mismatch: ${existing_error}")
endif()
run_case(existing_cyclic 1 "${cycle}" -o "${sentinel}")
if(NOT existing_cyclic_error MATCHES "output already exists")
    message(FATAL_ERROR "cyclic no-clobber diagnostic missing")
endif()
run_case(existing_rejected 1 --max-steps=60 "${factorial}" -o "${sentinel}")
file(SHA256 "${sentinel}" after)
if(NOT before STREQUAL after OR NOT existing_rejected_error MATCHES "unsupported scalar Wasm closure")
    message(FATAL_ERROR "existing sentinel changed or rejection missing")
endif()
set(link "${TEST_DIR}/dangling.wasm")
set(target "${TEST_DIR}/never-created.wasm")
execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${target}" "${link}"
    RESULT_VARIABLE link_result)
if(NOT link_result EQUAL 0)
    message(FATAL_ERROR "cannot create dangling symlink")
endif()
run_case(dangling 1 "${valid}" -o "${link}")
if(NOT dangling_error MATCHES "output already exists" OR NOT IS_SYMLINK "${link}"
    OR EXISTS "${target}")
    message(FATAL_ERROR "dangling symlink changed: ${dangling_error}")
endif()
file(READ_SYMLINK "${link}" actual_target)
if(NOT actual_target STREQUAL target)
    message(FATAL_ERROR "dangling symlink target changed")
endif()
run_case(no_parent 1 "${valid}" -o "${TEST_DIR}/nonexistent/output.wasm")
if(NOT no_parent_error MATCHES "open output directory")
    message(FATAL_ERROR "missing parent diagnostic: ${no_parent_error}")
endif()
file(GLOB remnants "${TEST_DIR}/.sol-wasm-*")
if(remnants)
    message(FATAL_ERROR "staging remnants: ${remnants}")
endif()
