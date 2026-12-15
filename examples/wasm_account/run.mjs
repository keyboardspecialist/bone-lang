import assert from 'assert';
import fs from 'fs';
import { instantiate, BoneFailure } from '../../host/bone.mjs';

assert.strictEqual(process.argv.length, 3, 'usage: node run.mjs <account.wasm>');

async function main() {
    // One instance serves every call; each call starts from a fresh heap.
    const program = await instantiate(fs.readFileSync(process.argv[2]));

    // The host owns each balance and commits a result only when the call succeeds.
    function apply(account, credit) {
        try {
            account.balance = program.run([account.balance, credit]);
            return null;
        } catch (failure) {
            assert.ok(failure instanceof BoneFailure);
            return failure;
        }
    }
    const show = (failure) =>
        `${failure.code} at ${failure.file}:${failure.line}:${failure.column}: ${failure.message}`;

    const account = { balance: 500n };
    const debit = apply(account, -25n);
    assert.ok(debit !== null);
    assert.strictEqual(debit.code, 'BONE-RUNTIME-ENSURE-VIOLATION');
    assert.strictEqual(account.balance, 500n);
    console.log(`debit rejected: ${show(debit)}; balance=${account.balance}`);

    assert.strictEqual(apply(account, 0n), null);
    assert.strictEqual(account.balance, 500n);
    console.log(`zero credit: balance=${account.balance}`);

    assert.strictEqual(apply(account, 125n), null);
    assert.strictEqual(account.balance, 625n);
    console.log(`credit: balance=${account.balance}`);

    const maxAccount = { balance: 9223372036854775807n };
    const overflow = apply(maxAccount, 1n);
    assert.ok(overflow !== null);
    assert.strictEqual(overflow.code, 'BONE-RUNTIME-INTEGER-OVERFLOW');
    assert.strictEqual(maxAccount.balance, 9223372036854775807n);
    console.log(`overflow rejected: ${show(overflow)}; balance=${maxAccount.balance}`);

    // The same instance keeps working after a failure.
    assert.strictEqual(apply(maxAccount, 0n), null);
    assert.strictEqual(maxAccount.balance, 9223372036854775807n);
    assert.strictEqual(account.balance, 625n);
    console.log(`recovery: balance=${maxAccount.balance}`);
}

main().catch((error) => {
    console.error(error);
    process.exitCode = 1;
});
