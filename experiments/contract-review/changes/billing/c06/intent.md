A cleanup of the ledger module ahead of adding more posting kinds. Four of
the posting builders (`credit_use_postings`, `refund_postings`,
`late_fee_postings` and `write_off_postings`) each spelled out the same
three steps: start from no postings, debit one account, credit another with
the same amount. They now call a new private helper, `transfer`, that does
exactly that, including posting nothing when the amount is zero. `balances`
no longer keeps a second running map and then copies it into chart order;
it walks the chart once and, for every account that has at least one
posting, takes its balance from `account_balance`, which is what its
postcondition already compares against. No result changes: every builder
returns the same postings in the same order, `balances` returns the same
accounts in the same order with the same amounts (an account whose postings
cancel out is still listed, with zero), and the public contracts are the
same.
