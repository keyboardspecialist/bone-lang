module billing.collections

use billing.customers.insert_sorted
use billing.invoices.Invoice
use billing.invoices.balance_due
use billing.invoices.is_fee_invoice
use billing.invoices.is_open
use billing.money.BasisPoints
use billing.money.Cents
use billing.money.Rounding
use billing.money.apply_rate
use billing.money.max_of
use billing.money.min_of

/// An aging bucket: how long an invoice is past its due day.
public enum Bucket {
    current,
    days_1_30,
    days_31_60,
    days_61_90,
    over_90,
}

/// One customer's open balance, split by bucket, before it is checked.
public record AgingRecord {
    customer: Text,
    current: Int64,
    days_1_30: Int64,
    days_31_60: Int64,
    days_61_90: Int64,
    over_90: Int64,
    total: Int64,
}

/// An aging row whose buckets are not negative and add up to its total.
public type AgingRow = refined AgingRecord where self.current >= 0 && self.days_1_30 >= 0 && self.days_31_60 >= 0 && self.days_61_90 >= 0 && self.over_90 >= 0 && self.total == self.current + self.days_1_30 + self.days_31_60 + self.days_61_90 + self.over_90

/// How firmly a customer has been reminded of an overdue invoice.
public enum Level {
    none,
    friendly,
    firm,
    final_notice,
    collections,
}

/// The late fee rules before they are checked.
public record FeeRecord {
    /// Days past the due day before the first fee.
    grace_days: Int64,
    /// The fee as a share of the overdue balance.
    rate: BasisPoints,
    /// The smallest fee charged.
    minimum: Cents,
    /// The most all fees on one invoice may add up to, as a share of its
    /// total.
    cap: BasisPoints,
    /// Days between two fees on one invoice.
    interval_days: Int64,
}

/// Late fee rules with a grace period of at most a year and at least a day
/// between fees.
public type FeePolicy = refined FeeRecord where self.grace_days >= 0 && self.grace_days <= 365 && self.interval_days > 0 && self.interval_days <= 365

/// What a dunning run decided for one invoice.
public record Reminder {
    invoice: Int64,
    customer: Text,
    level: Level,
    days_overdue: Int64,
    balance: Int64,
    fee: Cents,
}

/// What dunning remembers between runs, by invoice number.
public record DunningState {
    levels: Map<Int64, Level>,
    /// The fees charged so far.
    fees: Map<Int64, Cents>,
    /// The day of the last fee.
    fee_days: Map<Int64, Int64>,
}

/// How many days invoice is past its due day on today; zero when it is not
/// yet due.
public function days_overdue(invoice: Invoice, today: Int64) -> Int64
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
ensures { result == max_of(today - invoice.value.due_day, 0) }
{
    if today <= invoice.value.due_day {
        return 0
    }
    return today - invoice.value.due_day
}

/// The bucket for an invoice days past due.
public function bucket_for(days: Int64) -> Bucket
effects { pure }
requires { days >= 0 }
ensures { (result == Bucket.current) == (days == 0) }
{
    if days == 0 {
        return Bucket.current
    }
    if days <= 30 {
        return Bucket.days_1_30
    }
    if days <= 60 {
        return Bucket.days_31_60
    }
    if days <= 90 {
        return Bucket.days_61_90
    }
    return Bucket.over_90
}

/// The name of bucket, as reports print it.
public function bucket_name(bucket: Bucket) -> Text
effects { pure }
{
    return match bucket {
        current => "current"
        days_1_30 => "1-30"
        days_31_60 => "31-60"
        days_61_90 => "61-90"
        over_90 => "90+"
    }
}

/// An aging row for customer with nothing in it.
public function empty_row(customer: Text) -> AgingRow
effects { pure }
ensures { result.value.total == 0 && result.value.customer == customer }
{
    return AgingRow(AgingRecord { customer = customer, current = 0, days_1_30 = 0, days_31_60 = 0, days_61_90 = 0, over_90 = 0, total = 0 })
}

/// row with amount added to bucket.
public function add_to_bucket(row: AgingRow, bucket: Bucket, amount: Int64) -> AgingRow
effects { pure }
requires { amount >= 0 && amount <= 100_000_000_000 }
ensures { result.value.total == row.value.total + amount && result.value.customer == row.value.customer }
{
    var fields = row.value
    match bucket {
        current => { fields.current += amount }
        days_1_30 => { fields.days_1_30 += amount }
        days_31_60 => { fields.days_31_60 += amount }
        days_61_90 => { fields.days_61_90 += amount }
        over_90 => { fields.over_90 += amount }
    }
    fields.total += amount
    return AgingRow(fields)
}

/// customer's open balances on today, by bucket.
public function aging_row(invoices: Map<Int64, Invoice>, customer: Text, today: Int64) -> AgingRow
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
ensures {
    result.value.customer == customer
    result.value.total == sum (_, invoice) in invoices { if invoice.value.customer == customer && is_open(invoice) { balance_due(invoice) } else { 0 } }
}
{
    var row = empty_row(customer)
    for (_, invoice) in invoices {
        if invoice.value.customer == customer && is_open(invoice) {
            row = add_to_bucket(row, bucket_for(days_overdue(invoice, today)), balance_due(invoice))
        }
    }
    return row
}

/// An aging row for every customer with an open invoice, in customer order.
public function aging_report(invoices: Map<Int64, Invoice>, today: Int64) -> List<AgingRow>
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
ensures {
    sum row in result { row.value.total } == sum (_, invoice) in invoices { if is_open(invoice) { balance_due(invoice) } else { 0 } }
    all row in result { row.value.total > 0 }
}
{
    var customers: List<Text> = []
    for (_, invoice) in invoices {
        if is_open(invoice) && !any known in customers { known == invoice.value.customer } {
            customers = insert_sorted(customers, invoice.value.customer)
        }
    }
    var rows: List<AgingRow> = []
    for customer in customers {
        rows += [aging_row(invoices, customer, today)]
    }
    return rows
}

/// The rows added up, under the customer name `TOTAL`.
public function aging_totals(rows: List<AgingRow>) -> AgingRow
effects { pure }
requires { sum row in rows { row.value.total } <= 100_000_000_000 }
ensures { result.value.total == sum row in rows { row.value.total } }
{
    var fields = empty_row("TOTAL").value
    for row in rows {
        fields.current += row.value.current
        fields.days_1_30 += row.value.days_1_30
        fields.days_31_60 += row.value.days_31_60
        fields.days_61_90 += row.value.days_61_90
        fields.over_90 += row.value.over_90
        fields.total += row.value.total
    }
    return AgingRow(fields)
}

/// The position of level in the order of escalation, from 0 for none to 4
/// for collections.
public function level_rank(level: Level) -> Int64
effects { pure }
ensures { result >= 0 && result <= 4 }
{
    return match level {
        none => 0
        friendly => 1
        firm => 2
        final_notice => 3
        collections => 4
    }
}

/// The name of level, as reports print it.
public function level_name(level: Level) -> Text
effects { pure }
{
    return match level {
        none => "none"
        friendly => "friendly"
        firm => "firm"
        final_notice => "final"
        collections => "collections"
    }
}

/// The level an invoice days past due deserves: friendly from the first
/// day, firm from day 15, final from day 45, collections from day 75.
public function target_level(days: Int64) -> Level
effects { pure }
requires { days >= 0 }
{
    if days >= 75 {
        return Level.collections
    }
    if days >= 45 {
        return Level.final_notice
    }
    if days >= 15 {
        return Level.firm
    }
    if days >= 1 {
        return Level.friendly
    }
    return Level.none
}

/// The level after previous for an invoice days past due. Reminders
/// escalate one level per run at most and never step back while the invoice
/// is overdue; an invoice that is not overdue has none.
public function next_level(previous: Level, days: Int64) -> Level
effects { pure }
requires { days >= 0 }
ensures {
    days > 0 || result == Level.none
    days == 0 || level_rank(result) >= level_rank(previous)
    level_rank(result) <= level_rank(previous) + 1 || days == 0
}
{
    if days == 0 {
        return Level.none
    }
    let target = level_rank(target_level(days))
    let current = level_rank(previous)
    if target > current {
        return [Level.friendly, Level.firm, Level.final_notice, Level.collections][current]
    }
    return previous
}

/// The late fee to charge on invoice on today, when the fees charged on it
/// so far are charged and the last was on last_fee_day. No fee is due
/// within the grace period or within interval_days of the last fee. A fee
/// is rate of the balance, rounded half up, or the minimum if that is
/// more, and is cut so that all fees stay within the cap of the invoice's
/// total.
public function late_fee(invoice: Invoice, policy: FeePolicy, charged: Cents, last_fee_day: Option<Int64>, today: Int64) -> Cents
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
ensures { charged.value + result.value <= max_of(apply_rate(invoice.value.total, policy.value.cap, Rounding.down).value, charged.value) }
{
    let rules = policy.value
    if !is_open(invoice) || days_overdue(invoice, today) <= rules.grace_days {
        return Cents(0)
    }
    match last_fee_day {
        some(day) => {
            if today - day < rules.interval_days {
                return Cents(0)
            }
        }
        none => {}
    }
    let balance = Cents(balance_due(invoice))
    let fee = max_of(apply_rate(balance, rules.rate, Rounding.half_up).value, rules.minimum.value)
    let room = apply_rate(invoice.value.total, rules.cap, Rounding.down).value - charged.value
    if room <= 0 {
        return Cents(0)
    }
    return Cents(min_of(fee, room))
}

/// A dunning run on today: for every open invoice that is not itself a late
/// fee, the next reminder level and any late fee, kept in state. Returns a
/// reminder for every invoice whose level rose or that was charged a fee,
/// the most overdue first and, among equally overdue ones, the lowest
/// number first. Invoices that are no longer overdue are dropped from the
/// levels.
public function run_dunning(invoices: Map<Int64, Invoice>, state: inout DunningState, policy: FeePolicy, today: Int64) -> List<Reminder>
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
ensures {
    all reminder in result { reminder.days_overdue > 0 && level_rank(reminder.level) > 0 }
    all i in 1 .. length(result) { result[i - 1].days_overdue >= result[i].days_overdue }
}
{
    var reminders: List<Reminder> = []
    for (number, invoice) in invoices {
        let days = days_overdue(invoice, today)
        if !is_open(invoice) || days == 0 || is_fee_invoice(invoice) {
            if get(state.levels, number) != Option.none {
                state.levels = remove(state.levels, number)
            }
        } else {
            let previous = match get(state.levels, number) {
                some(level) => level
                none => Level.none
            }
            let level = next_level(previous, days)
            let charged = match get(state.fees, number) {
                some(fees) => fees
                none => Cents(0)
            }
            let fee = late_fee(invoice, policy, charged, get(state.fee_days, number), today)
            state.levels[number] = level
            if fee.value > 0 {
                state.fees[number] = Cents(charged.value + fee.value)
                state.fee_days[number] = today
            }
            if level != previous || fee.value > 0 {
                let reminder = Reminder { invoice = number, customer = invoice.value.customer, level = level, days_overdue = days, balance = balance_due(invoice), fee = fee }
                var placed: List<Reminder> = []
                var done = false
                for existing in reminders {
                    if !done && (days > existing.days_overdue || days == existing.days_overdue && number < existing.invoice) {
                        placed += [reminder]
                        done = true
                    }
                    placed += [existing]
                }
                if !done {
                    placed += [reminder]
                }
                reminders = placed
            }
        }
    }
    return reminders
}
