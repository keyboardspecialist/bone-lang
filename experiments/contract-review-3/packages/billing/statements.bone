module billing.statements

use billing.collections.AgingRow
use billing.collections.Bucket
use billing.collections.Reminder
use billing.collections.aging_row
use billing.collections.aging_totals
use billing.collections.bucket_name
use billing.collections.days_overdue
use billing.collections.level_name
use billing.customers.Customer
use billing.invoices.Invoice
use billing.invoices.Status
use billing.invoices.balance_due
use billing.invoices.due_before
use billing.invoices.format_number
use billing.invoices.status_name
use billing.ledger.TrialBalance
use billing.ledger.account_name
use billing.money.format_cents
use billing.payments.Payment
use billing.pricing.category_name

/// text with spaces in front to make width characters. Longer text is left
/// as it is.
public function pad_left(text: Text, width: Int64) -> Text
effects { pure }
requires { width >= 0 && width <= 200 }
ensures { length(result) == max_length(text, width) }
{
    var padded = text
    while length(padded) < width decreases { width - length(padded) } {
        padded = " " + padded
    }
    return padded
}

/// text with spaces after it to make width characters. Longer text is left
/// as it is.
public function pad_right(text: Text, width: Int64) -> Text
effects { pure }
requires { width >= 0 && width <= 200 }
ensures { length(result) == max_length(text, width) }
{
    var padded = text
    while length(padded) < width decreases { width - length(padded) } {
        padded += " "
    }
    return padded
}

/// The length of text, or width if that is more.
function max_length(text: Text, width: Int64) -> Int64
effects { pure }
{
    if length(text) > width {
        return length(text)
    }
    return width
}

/// day as statements print it: `day 45`.
public function format_day(day: Int64) -> Text
effects { pure }
{
    return "day " + to_text(day)
}

/// An amount right-aligned in a column of width 12.
public function money_column(cents: Int64) -> Text
effects { pure }
ensures { length(result) >= 12 }
{
    return pad_left(format_cents(cents), 12)
}

/// The line of a statement for invoice on today: number, issue and due
/// days, total, what was paid or credited, the balance and the status, and
/// how late it is when it is late.
public function invoice_row(invoice: Invoice, today: Int64) -> Text
effects { pure }
requires { today >= 0 && today <= 10_000_000 }
{
    let fields = invoice.value
    var line = pad_right(format_number(fields.number), 12) + pad_right(format_day(fields.issue_day), 10) + pad_right(format_day(fields.due_day), 10)
    line += money_column(fields.total.value) + money_column(fields.paid.value + fields.credited.value) + money_column(balance_due(invoice))
    line += "  " + status_name(fields.status)
    let late = days_overdue(invoice, today)
    if late > 0 && balance_due(invoice) > 0 && fields.status != Status.written_off {
        line += " (" + to_text(late) + " days late)"
    }
    return line
}

/// The aging of row on one line.
public function aging_line(row: AgingRow) -> Text
effects { pure }
{
    let fields = row.value
    var line = pad_right(fields.customer, 10)
    line += money_column(fields.current) + money_column(fields.days_1_30) + money_column(fields.days_31_60)
    line += money_column(fields.days_61_90) + money_column(fields.over_90) + money_column(fields.total)
    return line
}

/// The aging report: a heading, a line per row, and a line of totals.
public function aging_table(rows: List<AgingRow>) -> List<Text>
effects { pure }
requires { sum row in rows { row.value.total } <= 100_000_000_000 }
ensures { length(result) == length(rows) + 2 }
{
    var heading = pad_right("customer", 10)
    for bucket in [Bucket.current, Bucket.days_1_30, Bucket.days_31_60, Bucket.days_61_90, Bucket.over_90] {
        heading += pad_left(bucket_name(bucket), 12)
    }
    var lines = [heading + pad_left("total", 12)]
    for row in rows {
        lines += [aging_line(row)]
    }
    return lines + [aging_line(aging_totals(rows))]
}

/// customer's statement on today: their invoices other than drafts and
/// void ones, the one that falls due first first; their payments; their
/// aging; credit on account; and the amount due.
public function statement(customer: Customer, invoices: Map<Int64, Invoice>, payments: List<Payment>, credit: Int64, today: Int64) -> List<Text>
effects { pure }
requires {
    today >= 0 && today <= 10_000_000
    credit >= 0 && credit <= 100_000_000_000
}
ensures { length(result) >= 6 }
{
    let fields = customer.value
    var lines = ["STATEMENT " + fields.name + " (" + fields.id + ") on " + format_day(today)]
    lines += ["terms net " + to_text(fields.terms_days) + ", credit limit " + format_cents(fields.credit_limit.value)]
    var shown: List<Invoice> = []
    for (_, invoice) in invoices {
        let status = invoice.value.status
        if invoice.value.customer == fields.id && status != Status.draft && status != Status.void {
            var placed: List<Invoice> = []
            var done = false
            for existing in shown {
                if !done && due_before(invoice, existing) {
                    placed += [invoice]
                    done = true
                }
                placed += [existing]
            }
            if !done {
                placed += [invoice]
            }
            shown = placed
        }
    }
    if length(shown) == 0 {
        lines += ["no invoices"]
    } else {
        lines += [pad_right("invoice", 12) + pad_right("issued", 10) + pad_right("due", 10) + pad_left("total", 12) + pad_left("settled", 12) + pad_left("balance", 12)]
        for invoice in shown {
            lines += [invoice_row(invoice, today)]
        }
    }
    for payment in payments {
        if payment.customer == fields.id {
            lines += ["payment " + format_day(payment.day) + " " + format_cents(payment.amount.value)]
        }
    }
    let row = aging_row(invoices, fields.id, today)
    lines += ["aging current " + format_cents(row.value.current) + " | 1-30 " + format_cents(row.value.days_1_30) + " | 31-60 " + format_cents(row.value.days_31_60) + " | 61-90 " + format_cents(row.value.days_61_90) + " | 90+ " + format_cents(row.value.over_90)]
    lines += ["credit on account " + format_cents(credit)]
    let due = row.value.total - credit
    if due > 0 {
        lines += ["amount due " + format_cents(due)]
    } else {
        lines += ["amount due 0.00"]
    }
    return lines
}

/// invoice in full: a heading, a line per item, the tax by category, and
/// the totals.
public function invoice_detail(invoice: Invoice) -> List<Text>
effects { pure }
ensures { length(result) == length(invoice.value.lines) + length(invoice.value.taxes) + 5 }
{
    let fields = invoice.value
    var lines = [format_number(fields.number) + " " + fields.customer + " " + status_name(fields.status) + " issued " + format_day(fields.issue_day) + " due " + format_day(fields.due_day)]
    for line in fields.lines {
        let item = line.value
        var text = "  " + pad_right(item.sku, 10) + pad_left(to_text(item.quantity.value), 6) + " x " + format_cents(item.unit_cents.value)
        text += " = " + format_cents(item.gross.value)
        if item.discount.value > 0 {
            text += " less " + format_cents(item.discount.value)
        }
        lines += [text]
    }
    for tax_line in fields.taxes {
        lines += ["  tax " + category_name(tax_line.category) + " " + to_text(tax_line.rate.value) + "bp on " + format_cents(tax_line.base.value) + " = " + format_cents(tax_line.tax.value)]
    }
    lines += ["  subtotal " + format_cents(fields.subtotal.value)]
    lines += ["  discount " + format_cents(fields.discount.value)]
    lines += ["  tax " + format_cents(fields.tax.value)]
    lines += ["  total " + format_cents(fields.total.value)]
    return lines
}

/// A reminder on one line.
public function reminder_line(reminder: Reminder) -> Text
effects { pure }
{
    var line = "remind " + reminder.customer + " " + format_number(reminder.invoice) + " " + level_name(reminder.level)
    line += " " + to_text(reminder.days_overdue) + " days, balance " + format_cents(reminder.balance)
    if reminder.fee.value > 0 {
        line += ", fee " + format_cents(reminder.fee.value)
    }
    return line
}

/// The trial balance as text: a line per account and a line of totals.
public function trial_balance_lines(balance: TrialBalance) -> List<Text>
effects { pure }
ensures { length(result) == length(balance.rows) + 1 }
{
    var lines: List<Text> = []
    for row in balance.rows {
        lines += [pad_right(account_name(row.account), 16) + money_column(row.debit) + money_column(row.credit)]
    }
    return lines + [pad_right("total", 16) + money_column(balance.total_debit) + money_column(balance.total_credit)]
}
