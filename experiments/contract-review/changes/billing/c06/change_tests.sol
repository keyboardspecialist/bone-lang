module billing.change_tests

use billing.ledger.Account
use billing.ledger.Journal
use billing.ledger.balances
use billing.ledger.credit_use_postings
use billing.ledger.late_fee_postings
use billing.ledger.make_entry
use billing.ledger.post
use billing.ledger.refund_postings
use billing.ledger.reversed
use billing.ledger.trial_balance
use billing.ledger.write_off_postings
use billing.money.Cents

test "two-sided postings debit first, then credit the same amount" {
    let spent = credit_use_postings(Cents(250))
    let back = refund_postings(Cents(7))
    let fee = late_fee_postings(Cents(500))
    let lost = write_off_postings(Cents(1))
    length(spent) == 2 && spent[0].value.account == Account.customer_credit && spent[0].value.debit.value == 250 && spent[1].value.account == Account.receivable && spent[1].value.credit.value == 250 && back[0].value.account == Account.customer_credit && back[1].value.account == Account.cash && back[1].value.credit.value == 7 && fee[0].value.account == Account.receivable && fee[1].value.account == Account.late_fees && lost[0].value.account == Account.bad_debt && lost[1].value.account == Account.receivable && lost[0].value.debit.value == 1
}

test "zero amounts give no postings" {
    length(credit_use_postings(Cents(0))) == 0 && length(refund_postings(Cents(0))) == 0 && length(late_fee_postings(Cents(0))) == 0 && length(write_off_postings(Cents(0))) == 0
}

test "balances keep accounts that net to zero, in chart order" {
    var journal = Journal { entries = [] }
    let fee = try make_entry(journal, 1, "fee", late_fee_postings(Cents(500)))
    post(journal, fee)
    let undo = try make_entry(journal, 2, "undo", reversed(late_fee_postings(Cents(500))))
    post(journal, undo)
    let paid = try make_entry(journal, 3, "credit", refund_postings(Cents(40)))
    post(journal, paid)
    let found = balances(journal)
    keys(found) == [Account.cash, Account.receivable, Account.customer_credit, Account.late_fees] && found[Account.receivable] == 0 && found[Account.late_fees] == 0 && found[Account.cash] == -40 && found[Account.customer_credit] == 40 && length(trial_balance(journal).rows) == 2
}

test "balances of an empty journal" length(balances(Journal { entries = [] })) == 0
