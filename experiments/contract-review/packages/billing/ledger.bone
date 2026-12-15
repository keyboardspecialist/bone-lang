module billing.ledger

use billing.invoices.CreditNote
use billing.invoices.Invoice
use billing.money.Cents
use billing.money.max_cents

/// The accounts of the general ledger the billing system posts to.
public enum Account {
    cash,
    receivable,
    revenue,
    /// Contra revenue: discounts given on invoices.
    discounts,
    tax_payable,
    /// What the business owes customers who paid too much.
    customer_credit,
    late_fees,
    bad_debt,
}

/// One side of a journal entry: an amount debited or credited to an account.
public record PostingRecord {
    account: Account,
    debit: Cents,
    credit: Cents,
}

/// A posting with an amount on exactly one side.
public type Posting = refined PostingRecord where (self.debit.value > 0) != (self.credit.value > 0)

/// Why a journal entry cannot be made.
public enum LedgerError {
    unbalanced(debits: Int64, credits: Int64),
    too_few_postings(count: Int64),
}

/// A journal entry before it is checked.
public record EntryRecord {
    id: Int64,
    day: Int64,
    memo: Text,
    postings: List<Posting>,
}

/// A journal entry whose debits equal its credits.
public type JournalEntry = refined EntryRecord where self.id > 0 && length(self.postings) >= 2 && sum posting in self.postings { posting.value.debit.value } == sum posting in self.postings { posting.value.credit.value } fails LedgerError.unbalanced(sum posting in self.postings { posting.value.debit.value }, sum posting in self.postings { posting.value.credit.value })

/// The entries posted so far, in order.
public record Journal {
    entries: List<JournalEntry>,
}

/// One account's line in a trial balance.
public record TrialRow {
    account: Account,
    debit: Int64,
    credit: Int64,
}

/// The balances of all accounts that have any, and their totals.
public record TrialBalance {
    rows: List<TrialRow>,
    total_debit: Int64,
    total_credit: Int64,
}

/// Every account, in chart order.
public function chart() -> List<Account>
effects { pure }
ensures { length(result) == 8 }
{
    return [
        Account.cash,
        Account.receivable,
        Account.revenue,
        Account.discounts,
        Account.tax_payable,
        Account.customer_credit,
        Account.late_fees,
        Account.bad_debt,
    ]
}

/// The name of account, as reports print it.
public function account_name(account: Account) -> Text
effects { pure }
{
    return match account {
        cash => "cash"
        receivable => "receivable"
        revenue => "revenue"
        discounts => "discounts"
        tax_payable => "tax-payable"
        customer_credit => "customer-credit"
        late_fees => "late-fees"
        bad_debt => "bad-debt"
    }
}

/// postings with a debit of amount to account added, unless amount is zero.
public function debit(postings: List<Posting>, account: Account, amount: Int64) -> List<Posting>
effects { pure }
requires { amount >= 0 && amount <= max_cents() }
ensures { length(result) == length(postings) + (if amount > 0 { 1 } else { 0 }) }
{
    if amount == 0 {
        return postings
    }
    return postings + [Posting(PostingRecord { account = account, debit = Cents(amount), credit = Cents(0) })]
}

/// postings with a credit of amount to account added, unless amount is zero.
public function credit(postings: List<Posting>, account: Account, amount: Int64) -> List<Posting>
effects { pure }
requires { amount >= 0 && amount <= max_cents() }
ensures { length(result) == length(postings) + (if amount > 0 { 1 } else { 0 }) }
{
    if amount == 0 {
        return postings
    }
    return postings + [Posting(PostingRecord { account = account, debit = Cents(0), credit = Cents(amount) })]
}

/// postings with every debit made a credit and every credit a debit, to
/// undo an entry.
public function reversed(postings: List<Posting>) -> List<Posting>
effects { pure }
ensures {
    length(result) == length(postings)
    all i in 0 .. length(postings) { result[i].value.debit == postings[i].value.credit && result[i].value.credit == postings[i].value.debit }
}
{
    var flipped: List<Posting> = []
    for posting in postings {
        flipped += [Posting(PostingRecord { account = posting.value.account, debit = posting.value.credit, credit = posting.value.debit })]
    }
    return flipped
}

/// The id the next entry of journal gets.
public function next_entry_id(journal: Journal) -> Int64
effects { pure }
ensures { result == length(journal.entries) + 1 }
{
    return length(journal.entries) + 1
}

/// A balanced entry of postings, or the reason there is none.
public function make_entry(journal: Journal, day: Int64, memo: Text, postings: List<Posting>) -> JournalEntry
effects { fails<LedgerError> }
ensures {
    result.value.id == next_entry_id(journal)
    result.value.postings == postings
}
fails {
    LedgerError.too_few_postings(length(postings)) when length(postings) < 2
    unbalanced(_, _)
}
{
    return try JournalEntry(EntryRecord { id = next_entry_id(journal), day = day, memo = memo, postings = postings })
}

/// Adds entry to the end of journal.
public function post(journal: inout Journal, entry: JournalEntry) -> ()
effects { pure }
ensures { journal.entries == old(journal).entries + [entry] }
{
    journal.entries += [entry]
}

/// The postings for issuing invoice: the customer owes the total; revenue
/// is credited the subtotal, discounts debited the discount, and the tax is
/// owed to the tax authority.
public function invoice_postings(invoice: Invoice) -> List<Posting>
effects { pure }
ensures {
    sum posting in result { posting.value.debit.value } == sum posting in result { posting.value.credit.value }
}
{
    let fields = invoice.value
    var postings: List<Posting> = []
    postings = debit(postings, Account.receivable, fields.total.value)
    postings = debit(postings, Account.discounts, fields.discount.value)
    postings = credit(postings, Account.revenue, fields.subtotal.value)
    postings = credit(postings, Account.tax_payable, fields.tax.value)
    return postings
}

/// The postings for a payment of applied to invoices and unapplied kept as
/// customer credit.
public function payment_postings(applied: Cents, unapplied: Cents) -> List<Posting>
effects { pure }
requires { applied.value + unapplied.value <= max_cents() }
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.cash, applied.value + unapplied.value)
    postings = credit(postings, Account.receivable, applied.value)
    postings = credit(postings, Account.customer_credit, unapplied.value)
    return postings
}

/// The postings for using customer credit on invoices.
public function credit_use_postings(amount: Cents) -> List<Posting>
effects { pure }
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.customer_credit, amount.value)
    postings = credit(postings, Account.receivable, amount.value)
    return postings
}

/// The postings for a credit note: the tax part is no longer owed to the
/// tax authority, the rest reverses revenue, and the customer owes the
/// whole amount less.
public function credit_note_postings(note: CreditNote) -> List<Posting>
effects { pure }
requires { note.tax_part.value <= note.amount.value }
ensures {
    sum posting in result { posting.value.debit.value } == note.amount.value
    sum posting in result { posting.value.credit.value } == note.amount.value
}
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.revenue, note.amount.value - note.tax_part.value)
    postings = debit(postings, Account.tax_payable, note.tax_part.value)
    postings = credit(postings, Account.receivable, note.amount.value)
    return postings
}

/// The postings for paying amount of customer credit back in cash.
public function refund_postings(amount: Cents) -> List<Posting>
effects { pure }
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.customer_credit, amount.value)
    postings = credit(postings, Account.cash, amount.value)
    return postings
}

/// The postings for charging a late fee of amount.
public function late_fee_postings(amount: Cents) -> List<Posting>
effects { pure }
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.receivable, amount.value)
    postings = credit(postings, Account.late_fees, amount.value)
    return postings
}

/// The postings for writing off amount the customer will not pay.
public function write_off_postings(amount: Cents) -> List<Posting>
effects { pure }
{
    var postings: List<Posting> = []
    postings = debit(postings, Account.bad_debt, amount.value)
    postings = credit(postings, Account.receivable, amount.value)
    return postings
}

/// The balance of account over all of journal, debits less credits.
public function account_balance(journal: Journal, account: Account) -> Int64
effects { pure }
ensures { result == sum entry in journal.entries { sum posting in entry.value.postings { if posting.value.account == account { posting.value.debit.value - posting.value.credit.value } else { 0 } } } }
{
    var balance = 0
    for entry in journal.entries {
        for posting in entry.value.postings {
            if posting.value.account == account {
                balance += posting.value.debit.value - posting.value.credit.value
            }
        }
    }
    return balance
}

/// The balance of every account that has postings, debits less credits, in
/// chart order.
public function balances(journal: Journal) -> Map<Account, Int64>
effects { pure }
ensures { all (account, balance) in result { balance == account_balance(journal, account) } }
{
    var used: Map<Account, Int64> = [:]
    for entry in journal.entries {
        for posting in entry.value.postings {
            let change = posting.value.debit.value - posting.value.credit.value
            used[posting.value.account] = match get(used, posting.value.account) {
                some(balance) => balance + change
                none => change
            }
        }
    }
    var ordered: Map<Account, Int64> = [:]
    for account in chart() {
        match get(used, account) {
            some(balance) => { ordered[account] = balance }
            none => {}
        }
    }
    return ordered
}

/// The trial balance of journal: a row for every account with a nonzero
/// balance, on its debit or credit side.
public function trial_balance(journal: Journal) -> TrialBalance
effects { pure }
ensures {
    result.total_debit == result.total_credit
    result.total_debit == sum row in result.rows { row.debit }
    all row in result.rows { row.debit == 0 || row.credit == 0 }
}
{
    var rows: List<TrialRow> = []
    var total_debit = 0
    var total_credit = 0
    for (account, balance) in balances(journal) {
        if balance > 0 {
            rows += [TrialRow { account = account, debit = balance, credit = 0 }]
            total_debit += balance
        } else if balance < 0 {
            rows += [TrialRow { account = account, debit = 0, credit = -balance }]
            total_credit -= balance
        }
    }
    return TrialBalance { rows = rows, total_debit = total_debit, total_credit = total_credit }
}
