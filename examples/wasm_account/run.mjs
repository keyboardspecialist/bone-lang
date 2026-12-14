import assert from 'assert';
import fs from 'fs';

assert.strictEqual(process.argv.length, 3, 'usage: node run.mjs <account.wasm>');

// Failure codes are listed in docs/wasm-backend.md, "Module interface".
const INTEGER_OVERFLOW = 7;
const ENSURE_VIOLATION = 19;

// The entry's data parameters come through the import sol:argument, which
// is called with each parameter's position once the call has started.
let callArguments = [];
const module_ = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
assert.deepStrictEqual(WebAssembly.Module.imports(module_).map((item) => item.name),
    ['sol:argument']);
const instance = new WebAssembly.Instance(module_, {
    sol: { 'sol:argument': (position) => callArguments[Number(position)] },
});
const { launch, memory } = instance.exports;
assert.strictEqual(typeof launch, 'function');
assert.strictEqual(launch.length, 0);

// Spans are byte offsets into the package source; this package is one file.
const source = fs.readFileSync(new URL('main.sol', import.meta.url));

// A failed call traps; the module has stored the failure in exported globals.
function failure() {
    const exports = instance.exports;
    const start = exports.sol_failure_span_start.value;
    const end = exports.sol_failure_span_end.value;
    const pointer = Number(exports.sol_failure_message.value);
    let message = '';
    if (pointer !== 0) {
        const view = new DataView(memory.buffer);
        const length = Number(view.getBigInt64(pointer, true));
        message = Buffer.from(memory.buffer, pointer + 8, length).toString('utf8');
    }
    return {
        code: exports.sol_failure_code.value,
        message,
        source: source.subarray(start, end).toString('utf8'),
    };
}

// The host owns each balance and commits a result only when the call succeeds.
function apply(account, credit) {
    try {
        callArguments = [account.balance, credit];
        account.balance = launch();
        return null;
    } catch (error) {
        assert.ok(error instanceof WebAssembly.RuntimeError);
        return failure();
    }
}

const account = { balance: 500n };
const debit = apply(account, -25n);
assert.ok(debit !== null);
assert.strictEqual(debit.code, ENSURE_VIOLATION);
assert.strictEqual(account.balance, 500n);
console.log(`debit rejected: code=${debit.code} at \`${debit.source}\`: ${debit.message}; balance=${account.balance}`);

assert.strictEqual(apply(account, 0n), null);
assert.strictEqual(account.balance, 500n);
console.log(`zero credit: balance=${account.balance}`);

assert.strictEqual(apply(account, 125n), null);
assert.strictEqual(account.balance, 625n);
console.log(`credit: balance=${account.balance}`);

const maxAccount = { balance: 9223372036854775807n };
const overflow = apply(maxAccount, 1n);
assert.ok(overflow !== null);
assert.strictEqual(overflow.code, INTEGER_OVERFLOW);
assert.strictEqual(maxAccount.balance, 9223372036854775807n);
console.log(`overflow rejected: code=${overflow.code} at \`${overflow.source}\`: ${overflow.message}; balance=${maxAccount.balance}`);

// The same instance keeps working after a failure.
assert.strictEqual(apply(maxAccount, 0n), null);
assert.strictEqual(maxAccount.balance, 9223372036854775807n);
assert.strictEqual(account.balance, 625n);
console.log(`recovery: balance=${maxAccount.balance}`);
