import assert from 'assert';
import fs from 'fs';

assert.strictEqual(process.argv.length, 3, 'usage: node run.mjs <account.wasm>');

const module_ = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
assert.strictEqual(WebAssembly.Module.imports(module_).length, 0);
const instance = new WebAssembly.Instance(module_);
const functions = WebAssembly.Module.exports(module_).filter((entry) => entry.kind === 'function');
assert.strictEqual(functions.length, 1);
const run = instance.exports[functions[0].name];
assert.strictEqual(run.length, 2);
const code = instance.exports['sol.p42.failure_code.unstable'];
const site = instance.exports['sol.p42.failure_site.unstable'];
assert.ok(code instanceof WebAssembly.Global);
assert.ok(site instanceof WebAssembly.Global);

// The host owns each balance. A failed Wasm result is never committed.
function apply(account, credit) {
    const result = run(account.balance, credit);
    const failureCode = code.value;
    const failureSite = site.value;
    if (failureCode === 0) account.balance = result;
    return { result, failureCode, failureSite };
}

const account = { balance: 500n };
const debit = apply(account, -25n);
assert.strictEqual(debit.failureCode, 14);
assert.ok(debit.failureSite > 0);
assert.strictEqual(account.balance, 500n);
console.log(`debit rejected: code=${debit.failureCode} site=${debit.failureSite} balance=${account.balance}`);

const zero = apply(account, 0n);
assert.strictEqual(zero.result, 500n);
assert.strictEqual(zero.failureCode, 0);
assert.strictEqual(zero.failureSite, 0);
assert.strictEqual(account.balance, 500n);
console.log(`zero credit: balance=${account.balance} code=${zero.failureCode} site=${zero.failureSite}`);

const credit = apply(account, 125n);
assert.strictEqual(credit.result, 625n);
assert.strictEqual(credit.failureCode, 0);
assert.strictEqual(credit.failureSite, 0);
assert.strictEqual(account.balance, 625n);
console.log(`credit: balance=${account.balance} code=${credit.failureCode} site=${credit.failureSite}`);

const maxAccount = { balance: 9223372036854775807n };
const overflow = apply(maxAccount, 1n);
assert.strictEqual(overflow.failureCode, 2);
assert.ok(overflow.failureSite > 0);
assert.notStrictEqual(overflow.failureSite, debit.failureSite);
assert.strictEqual(maxAccount.balance, 9223372036854775807n);
console.log(`overflow rejected: code=${overflow.failureCode} site=${overflow.failureSite} balance=${maxAccount.balance}`);

const recovery = apply(maxAccount, 0n);
assert.strictEqual(recovery.result, 9223372036854775807n);
assert.strictEqual(recovery.failureCode, 0);
assert.strictEqual(recovery.failureSite, 0);
assert.strictEqual(maxAccount.balance, 9223372036854775807n);
assert.strictEqual(account.balance, 625n);
console.log(`recovery: balance=${maxAccount.balance} code=${recovery.failureCode} site=${recovery.failureSite}`);
