module billing.commands

use billing.collections.DunningState
use billing.collections.FeePolicy
use billing.collections.FeeRecord
use billing.collections.aging_report
use billing.collections.run_dunning
use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.add_customer
use billing.customers.find_customer
use billing.customers.new_customer
use billing.customers.set_hold
use billing.invoices.CreditNote
use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.balance_due
use billing.invoices.build_invoice
use billing.invoices.credit_invoice
use billing.invoices.exposure
use billing.invoices.fee_invoice
use billing.invoices.find_invoice
use billing.invoices.format_number
use billing.invoices.issue
use billing.invoices.next_number
use billing.invoices.status_name
use billing.invoices.transition
use billing.ledger.Journal
use billing.ledger.JournalEntry
use billing.ledger.LedgerError
use billing.ledger.Posting
use billing.ledger.credit_note_postings
use billing.ledger.credit_use_postings
use billing.ledger.invoice_postings
use billing.ledger.late_fee_postings
use billing.ledger.make_entry
use billing.ledger.payment_postings
use billing.ledger.post
use billing.ledger.refund_postings
use billing.ledger.reversed
use billing.ledger.trial_balance
use billing.ledger.write_off_postings
use billing.money.BasisPoints
use billing.money.Cents
use billing.money.format_cents
use billing.payments.Payment
use billing.payments.Strategy
use billing.payments.add_credit
use billing.payments.allocate_payment
use billing.payments.applied_total
use billing.payments.apply_credit
use billing.payments.credit_of
use billing.payments.describe
use billing.payments.refund
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
use billing.pricing.PricingError
use billing.pricing.Product
use billing.pricing.Promo
use billing.pricing.PromoKind
use billing.pricing.PromoRecord
use billing.pricing.Quantity
use billing.pricing.TaxCategory
use billing.pricing.VolumeTier
use billing.pricing.add_product
use billing.pricing.find_product
use billing.pricing.find_promo
use billing.pricing.parse_category
use billing.pricing.simple_product
use billing.pricing.unit_price
use billing.pricing.with_break
use billing.statements.aging_table
use billing.statements.invoice_detail
use billing.statements.reminder_line
use billing.statements.statement
use billing.statements.trial_balance_lines
use billing.tax.TaxTable
use billing.tax.standard_table

/// One command of the billing language.
public enum Command {
    /// `customer ID REGION LIMIT TERMS taxable|exempt`
    add_customer(id: Text, region: Text, limit: Int64, terms: Int64, exempt: Bool),
    /// `product SKU CATEGORY PRICE`
    add_product(sku: Text, category: TaxCategory, price: Int64),
    /// `break SKU QUANTITY PRICE`
    add_break(sku: Text, quantity: Int64, price: Int64),
    /// `promo CODE percent|amount VALUE MINIMUM FIRST LAST stack|solo`
    add_promo(code: Text, percent: Bool, value: Int64, minimum: Int64, first: Int64, last: Int64, stackable: Bool),
    /// `invoice CUSTOMER DAY (SKU QUANTITY)... (with CODE)... end`
    invoice(customer: Text, day: Int64, lines: List<(Text, Int64)>, promos: List<Text>),
    /// `pay CUSTOMER AMOUNT DAY`
    pay(customer: Text, amount: Int64, day: Int64),
    /// `credit NUMBER AMOUNT DAY`
    credit(number: Int64, amount: Int64, day: Int64),
    /// `refund CUSTOMER AMOUNT DAY`
    refund(customer: Text, amount: Int64, day: Int64),
    /// `void NUMBER`
    void(number: Int64),
    /// `writeoff NUMBER DAY`
    write_off(number: Int64, day: Int64),
    /// `hold CUSTOMER` and `release CUSTOMER`
    hold(customer: Text, on: Bool),
    /// `dun DAY`
    dun(day: Int64),
    /// `aging DAY`
    aging(day: Int64),
    /// `statement CUSTOMER DAY`
    statement(customer: Text, day: Int64),
    /// `show NUMBER`
    show(number: Int64),
    /// `trial`
    trial,
}

/// Why words are not a list of commands. Positions count words from 1.
public enum ParseError {
    unknown_command(position: Int64, text: Text),
    missing_value(position: Int64),
    bad_number(position: Int64, text: Text),
    bad_choice(position: Int64, text: Text),
    unterminated(position: Int64),
}

/// Everything the billing system keeps.
public record Books {
    customers: Map<Text, Customer>,
    catalog: Map<Text, Product>,
    promos: Map<Text, Promo>,
    policy: DiscountPolicy,
    taxes: TaxTable,
    fees: FeePolicy,
    invoices: Map<Int64, Invoice>,
    journal: Journal,
    credits: Map<Text, Cents>,
    payments: List<Payment>,
    notes: List<CreditNote>,
    dunning: DunningState,
}

/// The word at index, or missing_value.
function word_at(words: List<Text>, index: Int64) -> Text
effects { fails<ParseError> }
requires { index >= 0 && index <= 1_000_000_000 }
{
    return match get(words, index) {
        some(word) => word
        none => {
            fail ParseError.missing_value(index + 1)
        }
    }
}

/// The whole number from 0 to ten billion at index.
public function number_at(words: List<Text>, index: Int64) -> Int64
effects { fails<ParseError> }
requires { index >= 0 && index <= 1_000_000_000 }
ensures { result >= 0 && result <= 10_000_000_000 }
fails {
    ParseError.missing_value(index + 1) when index >= length(words)
    bad_number(_, _)
}
{
    let word = try word_at(words, index)
    return match to_int(word) {
        some(value) if value >= 0 && value <= 10_000_000_000 => value
        _ => {
            fail ParseError.bad_number(index + 1, word)
        }
    }
}

/// The word at index, which must be yes or no; true for yes.
function choice_at(words: List<Text>, index: Int64, yes: Text, no: Text) -> Bool
effects { fails<ParseError> }
requires { index >= 0 && index <= 1_000_000_000 }
{
    let word = try word_at(words, index)
    if word == yes {
        return true
    }
    if word == no {
        return false
    }
    fail ParseError.bad_choice(index + 1, word)
}

/// The order lines and promotion codes of an invoice command whose first
/// line starts at index, and the index after its `end`.
function invoice_body(words: List<Text>, start: Int64) -> (List<(Text, Int64)>, List<Text>, Int64)
effects { fails<ParseError> }
requires { start >= 3 && start <= 1_000_000_000 }
{
    var lines: List<(Text, Int64)> = []
    var promos: List<Text> = []
    var index = start
    while index < length(words) decreases { length(words) - index } {
        let word = words[index]
        if word == "end" {
            return (lines, promos, index + 1)
        }
        if word == "with" {
            promos += [try word_at(words, index + 1)]
        } else {
            lines += [(word, try number_at(words, index + 1))]
        }
        index += 2
    }
    fail ParseError.unterminated(start - 2)
}

/// The commands words spell, in order.
public function parse_commands(words: List<Text>) -> List<Command>
effects { fails<ParseError> }
ensures { length(result) <= length(words) }
fails {
    unknown_command(_, _)
    missing_value(_)
    bad_number(_, _)
    bad_choice(_, _)
    unterminated(_)
}
{
    var commands: List<Command> = []
    var index = 0
    while index < length(words) decreases { length(words) - index } {
        let word = words[index]
        if word == "customer" {
            let id = try word_at(words, index + 1)
            let region = try word_at(words, index + 2)
            let limit = try number_at(words, index + 3)
            let terms = try number_at(words, index + 4)
            let exempt = try choice_at(words, index + 5, "exempt", "taxable")
            commands += [Command.add_customer(id, region, limit, terms, exempt)]
            index += 6
        } else if word == "product" {
            let sku = try word_at(words, index + 1)
            let name = try word_at(words, index + 2)
            let category = match parse_category(name) {
                some(found) => found
                none => {
                    fail ParseError.bad_choice(index + 3, name)
                }
            }
            commands += [Command.add_product(sku, category, try number_at(words, index + 3))]
            index += 4
        } else if word == "break" {
            commands += [Command.add_break(try word_at(words, index + 1), try number_at(words, index + 2), try number_at(words, index + 3))]
            index += 4
        } else if word == "promo" {
            let code = try word_at(words, index + 1)
            let percent = try choice_at(words, index + 2, "percent", "amount")
            let value = try number_at(words, index + 3)
            let minimum = try number_at(words, index + 4)
            let first = try number_at(words, index + 5)
            let last = try number_at(words, index + 6)
            let stackable = try choice_at(words, index + 7, "stack", "solo")
            commands += [Command.add_promo(code, percent, value, minimum, first, last, stackable)]
            index += 8
        } else if word == "invoice" {
            let customer = try word_at(words, index + 1)
            let day = try number_at(words, index + 2)
            let body = try invoice_body(words, index + 3)
            commands += [Command.invoice(customer, day, body.0, body.1)]
            index = body.2
        } else if word == "pay" || word == "refund" {
            let customer = try word_at(words, index + 1)
            let amount = try number_at(words, index + 2)
            let day = try number_at(words, index + 3)
            if word == "pay" {
                commands += [Command.pay(customer, amount, day)]
            } else {
                commands += [Command.refund(customer, amount, day)]
            }
            index += 4
        } else if word == "credit" {
            commands += [Command.credit(try number_at(words, index + 1), try number_at(words, index + 2), try number_at(words, index + 3))]
            index += 4
        } else if word == "void" || word == "show" {
            let number = try number_at(words, index + 1)
            if word == "void" {
                commands += [Command.void(number)]
            } else {
                commands += [Command.show(number)]
            }
            index += 2
        } else if word == "writeoff" {
            commands += [Command.write_off(try number_at(words, index + 1), try number_at(words, index + 2))]
            index += 3
        } else if word == "hold" || word == "release" {
            commands += [Command.hold(try word_at(words, index + 1), word == "hold")]
            index += 2
        } else if word == "dun" || word == "aging" {
            let day = try number_at(words, index + 1)
            if word == "dun" {
                commands += [Command.dun(day)]
            } else {
                commands += [Command.aging(day)]
            }
            index += 2
        } else if word == "statement" {
            commands += [Command.statement(try word_at(words, index + 1), try number_at(words, index + 2))]
            index += 3
        } else if word == "trial" {
            commands += [Command.trial]
            index += 1
        } else {
            fail ParseError.unknown_command(index + 1, word)
        }
    }
    return commands
}

/// The books the business opens with: no customers or products, the
/// standard tax table, 2% off orders from 1,000.00 and 5% from 5,000.00
/// with discounts capped at 20%, and a late fee of 1.5% of the balance,
/// at least 5.00, after 5 days' grace, every 30 days, up to 10% of the
/// invoice.
public function default_books() -> Books
effects { pure }
ensures {
    length(result.invoices) == 0 && length(result.journal.entries) == 0
    length(result.customers) == 0 && length(result.catalog) == 0
}
{
    return Books {
        customers = [:],
        catalog = [:],
        promos = [:],
        policy = DiscountPolicy(PolicyRecord {
                tiers = [
                    VolumeTier { min_subtotal = Cents(100_000), rate = BasisPoints(200) },
                    VolumeTier { min_subtotal = Cents(500_000), rate = BasisPoints(500) },
                ],
                cap = BasisPoints(2_000),
            }),
        taxes = standard_table(),
        fees = FeePolicy(FeeRecord { grace_days = 5, rate = BasisPoints(150), minimum = Cents(500), cap = BasisPoints(1_000), interval_days = 30 }),
        invoices = [:],
        journal = Journal { entries = [] },
        credits = [:],
        payments = [],
        notes = [],
        dunning = DunningState { levels = [:], fees = [:], fee_days = [:] },
    }
}

/// Whether every invoice of books is filed under its number and every
/// customer under their id.
public function consistent(books: Books) -> Bool
effects { pure }
{
    return all (number, invoice) in books.invoices { invoice.value.number == number } && all (id, customer) in books.customers { customer.value.id == id }
}

/// Posts a balanced entry of postings on day to the journal of books.
/// Postings that cancel out to nothing are not posted.
function record_entry(books: inout Books, day: Int64, memo: Text, postings: List<Posting>) -> ()
effects { pure }
requires { sum posting in postings { posting.value.debit.value } == sum posting in postings { posting.value.credit.value } }
{
    if length(postings) < 2 {
        return ()
    }
    let entry = try make_entry(books.journal, day, memo, postings) recover {
        made: JournalEntry => made
        LedgerError => {
            unreachable
        }
    }
    post(books.journal, entry)
}

/// Why a customer operation was refused, for the output.
public function explain_customer(error: CustomerError) -> Text
effects { pure }
{
    return match error {
        unknown(id) => "no customer " + id
        duplicate(id) => "customer " + id + " already exists"
        bad_terms(days) => "terms of " + to_text(days) + " days are not allowed"
        on_hold(id) => "customer " + id + " is on hold"
        over_limit(id, owed, limit) => "customer " + id + " would owe " + format_cents(owed) + " over a limit of " + format_cents(limit)
    }
}

/// Why a pricing operation was refused, for the output.
public function explain_pricing(error: PricingError) -> Text
effects { pure }
{
    return match error {
        unknown_product(sku) => "no product " + sku
        duplicate_product(sku) => "product " + sku + " already exists"
        unknown_promo(code) => "no promotion " + code
        promo_expired(code, day) => "promotion " + code + " is not valid on day " + to_text(day)
        promo_below_minimum(code, minimum) => "promotion " + code + " needs an order of " + format_cents(minimum)
        promo_not_stackable(code) => "promotion " + code + " cannot be combined"
    }
}

/// Why an invoice operation was refused, for the output.
public function explain_invoice(error: InvoiceError) -> Text
effects { pure }
{
    return match error {
        empty_order() => "the order has no lines"
        too_large(subtotal) => "a subtotal of " + format_cents(subtotal) + " is too large for one invoice"
        pricing(inner) => explain_pricing(inner)
        credit(inner) => explain_customer(inner)
        illegal_transition(number, from, to) => format_number(number) + " cannot go from " + status_name(from) + " to " + status_name(to)
        not_open(number) => format_number(number) + " is not open"
        over_balance(number, balance) => format_number(number) + " has only " + format_cents(balance) + " left"
        unknown_invoice(number) => "no invoice " + to_text(number)
    }
}

/// The order of an invoice command, with quantities checked.
function order_of(lines: List<(Text, Int64)>) -> List<OrderLine>
effects { fails<InvoiceError> }
{
    var order: List<OrderLine> = []
    for line in lines {
        if line.1 < 1 || line.1 > 10_000 {
            fail InvoiceError.too_large(line.1)
        }
        order += [OrderLine { sku = line.0, quantity = Quantity(line.1) }]
    }
    return order
}

/// Builds and issues customer's invoice on day, posts it, and uses any
/// credit the customer holds on it.
function invoice_command(books: inout Books, customer_id: Text, day: Int64, lines: List<(Text, Int64)>, codes: List<Text>) -> Text
effects { fails<InvoiceError> }
requires { consistent(books) }
{
    let customer = try find_customer(books.customers, customer_id) recover {
        found: Customer => found
        error: CustomerError => {
            fail InvoiceError.credit(error)
        }
    }
    var promos: List<Promo> = []
    for code in codes {
        promos += [try find_promo(books.promos, code) recover {
                found: Promo => found
                error: PricingError => {
                    fail InvoiceError.pricing(error)
                }
            }]
    }
    let order = try order_of(lines)
    let number = next_number(books.invoices)
    let draft = try build_invoice(number, customer, books.catalog, books.policy, books.taxes, order, promos, day)
    let issued = try issue(draft, customer, exposure(books.invoices, customer_id))
    books.invoices[number] = issued
    record_entry(books, day, "invoice " + format_number(number), invoice_postings(issued))
    var text = "issued " + format_number(number) + " to " + customer_id + " total " + format_cents(issued.value.total.value) + " due day " + to_text(issued.value.due_day)
    let used = apply_credit(books.invoices, books.credits, customer_id)
    let applied = applied_total(used)
    if applied.value > 0 {
        record_entry(books, day, "credit used by " + customer_id, credit_use_postings(applied))
        text += ", credit applied " + format_cents(applied.value)
    }
    return text
}

/// Applies a payment from customer, oldest invoice first unless one
/// matches it exactly, keeps the rest as credit, and posts it.
function pay_command(books: inout Books, customer_id: Text, amount: Int64, day: Int64) -> Text
effects { fails<CustomerError> }
requires { consistent(books) }
{
    try find_customer(books.customers, customer_id)
    if amount < 1 || amount > 100_000_000_000 {
        return "rejected payment from " + customer_id + ": the amount must be from 0.01 to 1,000,000,000.00"
    }
    let outcome = allocate_payment(books.invoices, customer_id, Cents(amount), Strategy.exact_then_oldest)
    let applied = applied_total(outcome)
    add_credit(books.credits, customer_id, outcome.unapplied)
    books.payments += [Payment { customer = customer_id, day = day, amount = Cents(amount), applied = applied }]
    record_entry(books, day, "payment from " + customer_id, payment_postings(applied, outcome.unapplied))
    var text = "payment " + format_cents(amount) + " from " + customer_id + " applied to " + describe(outcome)
    if outcome.unapplied.value > 0 {
        text += ", credit " + format_cents(outcome.unapplied.value)
    }
    return text
}

/// Issues a credit note for amount off invoice number and posts it.
function credit_command(books: inout Books, number: Int64, amount: Int64, day: Int64) -> Text
effects { fails<InvoiceError> }
{
    let invoice = try find_invoice(books.invoices, number)
    if amount < 1 || amount > 100_000_000_000 {
        fail InvoiceError.over_balance(number, balance_due(invoice))
    }
    let credited = try credit_invoice(invoice, Cents(amount), day, "credit")
    books.invoices[number] = credited.0
    books.notes += [credited.1]
    record_entry(books, day, "credit note on " + format_number(number), credit_note_postings(credited.1))
    return "credited " + format_cents(amount) + " on " + format_number(number) + ", tax " + format_cents(credited.1.tax_part.value) + ", balance " + format_cents(balance_due(credited.0))
}

/// Runs dunning on day, raising a late fee invoice for every fee charged.
function dun_command(books: inout Books, day: Int64) -> List<Text>
effects { pure }
requires {
    consistent(books)
    day >= 0 && day <= 1_000_000
}
{
    let reminders = run_dunning(books.invoices, books.dunning, books.fees, day)
    var lines: List<Text> = []
    for reminder in reminders {
        lines += [reminder_line(reminder)]
        if reminder.fee.value > 0 {
            let number = next_number(books.invoices)
            books.invoices[number] = fee_invoice(number, reminder.customer, day, reminder.invoice, reminder.fee)
            record_entry(books, day, "late fee " + format_number(number), late_fee_postings(reminder.fee))
        }
    }
    if length(lines) == 0 {
        lines = ["no reminders on day " + to_text(day)]
    }
    return lines
}

/// Carries out command on books and says what happened. A command that is
/// refused changes nothing and says why.
public function execute(books: inout Books, command: Command) -> List<Text>
effects { pure }
requires { consistent(books) }
ensures { consistent(books) && length(result) > 0 }
{
    match command {
        add_customer(id, region, limit, terms, exempt) => {
            if length(id) == 0 || length(region) == 0 || limit < 0 || limit > 100_000_000_000 {
                return ["rejected customer " + id]
            }
            let customer = try new_customer(id, id, region, Cents(limit), terms, exempt) recover {
                made: Customer => made
                error: CustomerError => {
                    return ["rejected customer " + id + ": " + explain_customer(error)]
                }
            }
            return try add_customer(books.customers, customer) recover {
                () => ["customer " + id + " in " + region + " net " + to_text(terms)]
                error: CustomerError => ["rejected customer " + id + ": " + explain_customer(error)]
            }
        }
        add_product(sku, category, price) => {
            if length(sku) == 0 || price < 1 || price > 10_000_000 {
                return ["rejected product " + sku + ": the price must be from 0.01 to 100,000.00"]
            }
            return try add_product(books.catalog, simple_product(sku, sku, category, Cents(price))) recover {
                () => ["product " + sku + " at " + format_cents(price)]
                error: PricingError => ["rejected product " + sku + ": " + explain_pricing(error)]
            }
        }
        add_break(sku, quantity, price) => {
            let product = try find_product(books.catalog, sku) recover {
                found: Product => found
                error: PricingError => {
                    return ["rejected break: " + explain_pricing(error)]
                }
            }
            if quantity < 2 || quantity > 10_000 || price < 0 || price >= unit_price(product, Quantity(quantity)).value {
                return ["rejected break for " + sku + ": it must lower the price of at least 2 units"]
            }
            books.catalog[sku] = with_break(product, quantity, Cents(price))
            return ["break " + sku + " from " + to_text(quantity) + " at " + format_cents(price)]
        }
        add_promo(code, percent, value, minimum, first, last, stackable) => {
            if length(code) == 0 || first > last || minimum < 0 || minimum > 100_000_000_000 || value < 0 || percent && value > 10_000 || !percent && value > 100_000_000_000 {
                return ["rejected promotion " + code]
            }
            let kind = if percent { PromoKind.percent_off(BasisPoints(value)) } else { PromoKind.amount_off(Cents(value)) }
            books.promos[code] = Promo(PromoRecord { code = code, kind = kind, min_subtotal = Cents(minimum), first_day = first, last_day = last, stackable = stackable })
            return ["promotion " + code]
        }
        invoice(customer, day, lines, codes) => {
            if day < 0 || day > 1_000_000 {
                return ["rejected invoice for " + customer + ": day " + to_text(day) + " is too late"]
            }
            return [try invoice_command(books, customer, day, lines, codes) recover {
                    text: Text => text
                    error: InvoiceError => "rejected invoice for " + customer + ": " + explain_invoice(error)
                }]
        }
        pay(customer, amount, day) => {
            return [try pay_command(books, customer, amount, day) recover {
                    text: Text => text
                    error: CustomerError => "rejected payment: " + explain_customer(error)
                }]
        }
        credit(number, amount, day) => {
            return [try credit_command(books, number, amount, day) recover {
                    text: Text => text
                    error: InvoiceError => "rejected credit: " + explain_invoice(error)
                }]
        }
        refund(customer, amount, day) => {
            if amount < 0 || amount > 100_000_000_000 {
                return ["rejected refund: too large"]
            }
            let left = try refund(books.credits, customer, Cents(amount)) recover {
                rest: Cents => rest
                zero_amount() => {
                    return ["rejected refund: nothing to refund"]
                }
                insufficient_credit(_, available, _) => {
                    return ["rejected refund: " + customer + " has only " + format_cents(available) + " credit"]
                }
            }
            record_entry(books, day, "refund to " + customer, refund_postings(Cents(amount)))
            return ["refunded " + format_cents(amount) + " to " + customer + ", credit left " + format_cents(left.value)]
        }
        void(number) => {
            let invoice = try find_invoice(books.invoices, number) recover {
                found: Invoice => found
                error: InvoiceError => {
                    return ["rejected void: " + explain_invoice(error)]
                }
            }
            let voided = try transition(invoice, Status.void) recover {
                done: Invoice => done
                error: InvoiceError => {
                    return ["rejected void: " + explain_invoice(error)]
                }
            }
            books.invoices[number] = voided
            if invoice.value.status != Status.draft {
                record_entry(books, invoice.value.issue_day, "void " + format_number(number), reversed(invoice_postings(invoice)))
            }
            return ["voided " + format_number(number)]
        }
        write_off(number, day) => {
            let invoice = try find_invoice(books.invoices, number) recover {
                found: Invoice => found
                error: InvoiceError => {
                    return ["rejected write-off: " + explain_invoice(error)]
                }
            }
            let written = try transition(invoice, Status.written_off) recover {
                done: Invoice => done
                error: InvoiceError => {
                    return ["rejected write-off: " + explain_invoice(error)]
                }
            }
            books.invoices[number] = written
            record_entry(books, day, "write-off " + format_number(number), write_off_postings(Cents(balance_due(invoice))))
            return ["wrote off " + format_cents(balance_due(invoice)) + " on " + format_number(number)]
        }
        hold(customer, on) => {
            return try set_hold(books.customers, customer, on) recover {
                () => if on { ["customer " + customer + " on hold"] } else { ["customer " + customer + " released"] }
                error: CustomerError => ["rejected hold: " + explain_customer(error)]
            }
        }
        dun(day) => {
            if day < 0 || day > 1_000_000 {
                return ["rejected dunning: day " + to_text(day) + " is too late"]
            }
            return dun_command(books, day)
        }
        aging(day) => {
            if day < 0 || day > 1_000_000 {
                return ["rejected aging: day " + to_text(day) + " is too late"]
            }
            return aging_table(aging_report(books.invoices, day))
        }
        statement(customer, day) => {
            if day < 0 || day > 1_000_000 {
                return ["rejected statement: day " + to_text(day) + " is too late"]
            }
            let found = try find_customer(books.customers, customer) recover {
                known: Customer => known
                error: CustomerError => {
                    return ["rejected statement: " + explain_customer(error)]
                }
            }
            return statement(found, books.invoices, books.payments, credit_of(books.credits, customer).value, day)
        }
        show(number) => {
            return try find_invoice(books.invoices, number) recover {
                invoice: Invoice => invoice_detail(invoice)
                error: InvoiceError => ["rejected show: " + explain_invoice(error)]
            }
        }
        trial() => {
            return trial_balance_lines(trial_balance(books.journal))
        }
    }
}

/// Parses words as commands and carries them out in order on the opening
/// books. Returns what every command said.
public function run_script(words: List<Text>) -> List<Text>
effects { fails<ParseError> }
{
    var books = default_books()
    var output: List<Text> = []
    for command in try parse_commands(words) {
        output += execute(books, command)
    }
    return output
}
