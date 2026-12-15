module billing.invoices

use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.check_credit
use billing.customers.due_day
use billing.money.Cents
use billing.money.allocate
use billing.money.zero_pad
use billing.pricing.Discount
use billing.pricing.DiscountPolicy
use billing.pricing.PricingError
use billing.pricing.Product
use billing.pricing.Promo
use billing.pricing.Quantity
use billing.pricing.TaxCategory
use billing.pricing.extended_price
use billing.pricing.find_product
use billing.pricing.order_discount
use billing.pricing.unit_price
use billing.tax.TaxLine
use billing.tax.TaxTable
use billing.tax.tax_breakdown
use billing.tax.tax_per_line
use billing.tax.total_tax

/// Where an invoice is in its life. Only payments and credit notes move an
/// invoice to partially_paid and paid.
public enum Status {
    draft,
    issued,
    partially_paid,
    /// Nothing is left to pay, by payments, credit notes or both.
    paid,
    void,
    written_off,
}

/// One line of an order: a product and how many.
public record OrderLine {
    sku: Text,
    quantity: Quantity,
}

/// A priced line of an invoice, before it is checked.
public record LineRecord {
    sku: Text,
    description: Text,
    category: TaxCategory,
    quantity: Quantity,
    unit_cents: Cents,
    gross: Cents,
    /// The line's share of the order discount.
    discount: Cents,
    net: Cents,
    /// The line's share of the tax of its category.
    tax: Cents,
}

/// A line whose amounts agree: gross is quantity times unit price, and net
/// is gross less discount.
public type InvoiceLine = refined LineRecord where self.gross.value == self.quantity.value * self.unit_cents.value && self.discount.value <= self.gross.value && self.net.value == self.gross.value - self.discount.value

/// An invoice before it is checked.
public record InvoiceRecord {
    number: Int64,
    customer: Text,
    issue_day: Int64,
    due_day: Int64,
    lines: List<InvoiceLine>,
    taxes: List<TaxLine>,
    subtotal: Cents,
    discount: Cents,
    tax: Cents,
    total: Cents,
    paid: Cents,
    credited: Cents,
    status: Status,
}

/// An invoice of at most 20,000,000.00 whose totals agree with its lines, that never has more paid
/// and credited than its total, and whose status agrees with its balance.
public type Invoice = refined InvoiceRecord where self.number > 0 && self.due_day >= self.issue_day && length(self.lines) > 0 && self.subtotal.value == sum line in self.lines { line.value.gross.value } && self.discount.value == sum line in self.lines { line.value.discount.value } && self.tax.value == sum line in self.lines { line.value.tax.value } && self.tax.value == sum tax_line in self.taxes { tax_line.tax.value } && self.total.value == self.subtotal.value - self.discount.value + self.tax.value && self.total.value <= 2_000_000_000 && self.paid.value + self.credited.value <= self.total.value && (self.status != Status.paid || self.paid.value + self.credited.value == self.total.value) && (self.status != Status.draft || self.paid.value + self.credited.value == 0) && (self.status != Status.void || self.paid.value + self.credited.value == 0)

/// A credit note: an amount taken off an invoice after it was issued.
public record CreditNote {
    invoice: Int64,
    day: Int64,
    amount: Cents,
    /// The part of amount that is tax given back.
    tax_part: Cents,
    reason: Text,
}

/// Why an operation on an invoice was refused.
public enum InvoiceError {
    empty_order,
    too_large(subtotal: Int64),
    pricing(error: PricingError),
    credit(error: CustomerError),
    illegal_transition(number: Int64, from: Status, to: Status),
    not_open(number: Int64),
    over_balance(number: Int64, balance: Int64),
    unknown_invoice(number: Int64),
}

/// The largest subtotal of one invoice.
public function invoice_limit() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 1_000_000_000
}

/// The name of status, as reports print it.
public function status_name(status: Status) -> Text
effects { pure }
{
    return match status {
        draft => "draft"
        issued => "issued"
        partially_paid => "part-paid"
        paid => "paid"
        void => "void"
        written_off => "written-off"
    }
}

/// Whether an invoice may move from status from to status to. Nothing
/// leaves paid, void or written_off, and nothing returns to draft.
public function can_transition(from: Status, to: Status) -> Bool
effects { pure }
ensures {
    !result || from != to
    !result || to != Status.draft
    !result || (from != Status.paid && from != Status.void && from != Status.written_off)
}
{
    return match from {
        draft => to == Status.issued || to == Status.void
        issued => to == Status.partially_paid || to == Status.paid || to == Status.void || to == Status.written_off
        partially_paid => to == Status.paid || to == Status.written_off
        paid => false
        void => false
        written_off => false
    }
}

/// What is left to pay on invoice.
public function balance_due(invoice: Invoice) -> Int64
effects { pure }
ensures { result == invoice.value.total.value - invoice.value.paid.value - invoice.value.credited.value }
{
    let fields = invoice.value
    return fields.total.value - fields.paid.value - fields.credited.value
}

/// Whether invoice is issued and not yet settled, so that it can be paid.
public function is_open(invoice: Invoice) -> Bool
effects { pure }
ensures { !result || balance_due(invoice) > 0 }
{
    let status = invoice.value.status
    return (status == Status.issued || status == Status.partially_paid) && balance_due(invoice) > 0
}

/// Whether a falls due before b: the earlier due day first, then the
/// earlier issue day, then the lower number.
public function due_before(a: Invoice, b: Invoice) -> Bool
effects { pure }
{
    if a.value.due_day != b.value.due_day {
        return a.value.due_day < b.value.due_day
    }
    if a.value.issue_day != b.value.issue_day {
        return a.value.issue_day < b.value.issue_day
    }
    return a.value.number < b.value.number
}

/// The invoice numbered number, as printed: `INV-000042`.
public function format_number(number: Int64) -> Text
effects { pure }
ensures { number < 0 || length(result) >= 10 }
{
    if number < 0 {
        return "INV-" + to_text(number)
    }
    return "INV-" + zero_pad(number, 6)
}

/// The number for the next invoice.
public function next_number(invoices: Map<Int64, Invoice>) -> Int64
effects { pure }
ensures { result > 0 }
{
    var highest = 0
    for (number, _) in invoices {
        if number > highest {
            highest = number
        }
    }
    return highest + 1
}

/// The draft invoice numbered number for customer's order, issued on
/// issue_day. Each line is priced at its product's unit price for its
/// quantity; the order discount is shared over the lines in proportion to
/// their gross amounts; tax is taken on the discounted amounts per tax
/// category and shared back over the lines the same way.
public function build_invoice(number: Int64, customer: Customer, catalog: Map<Text, Product>, policy: DiscountPolicy, table: TaxTable, order: List<OrderLine>, promos: List<Promo>, issue_day: Int64) -> Invoice
effects { fails<InvoiceError> }
requires {
    number > 0
    issue_day >= 0 && issue_day <= 1_000_000
}
ensures {
    result.value.number == number && result.value.customer == customer.value.id
    result.value.status == Status.draft
    length(result.value.lines) == length(order)
    result.value.subtotal.value <= invoice_limit()
    result.value.due_day == due_day(customer, issue_day)
    all i in 0 .. length(order) { result.value.lines[i].value.sku == order[i].sku && result.value.lines[i].value.quantity == order[i].quantity }
}
fails {
    InvoiceError.empty_order when length(order) == 0
    pricing(_)
    too_large(_)
}
{
    var products: List<Product> = []
    var grosses: List<Int64> = []
    var subtotal = 0
    for line in order {
        let product = try find_product(catalog, line.sku) recover {
            found: Product => found
            error: PricingError => {
                fail InvoiceError.pricing(error)
            }
        }
        products += [product]
        let gross = extended_price(product, line.quantity).value
        grosses += [gross]
        subtotal += gross
    }
    if subtotal > invoice_limit() {
        fail InvoiceError.too_large(subtotal)
    }
    let discount = try order_discount(policy, Cents(subtotal), promos, issue_day) recover {
        found: Discount => found
        error: PricingError => {
            fail InvoiceError.pricing(error)
        }
    }
    let line_discounts = allocate(discount.value.total, grosses)
    var taxed: List<(TaxCategory, Cents)> = []
    for i in 0 .. length(order) {
        taxed += [(products[i].value.category, Cents(grosses[i] - line_discounts[i].value))]
    }
    let taxes = tax_breakdown(table, customer.value.region, customer.value.tax_exempt, taxed)
    let line_taxes = tax_per_line(taxes, taxed)
    var lines: List<InvoiceLine> = []
    for i in 0 .. length(order) {
        let product = products[i].value
        lines += [InvoiceLine(LineRecord {
                    sku = product.sku,
                    description = product.name,
                    category = product.category,
                    quantity = order[i].quantity,
                    unit_cents = unit_price(products[i], order[i].quantity),
                    gross = Cents(grosses[i]),
                    discount = line_discounts[i],
                    net = taxed[i].1,
                    tax = line_taxes[i],
                })]
    }
    return Invoice(InvoiceRecord {
            number = number,
            customer = customer.value.id,
            issue_day = issue_day,
            due_day = due_day(customer, issue_day),
            lines = lines,
            taxes = taxes,
            subtotal = Cents(subtotal),
            discount = discount.value.total,
            tax = total_tax(taxes),
            total = Cents(subtotal - discount.value.total.value + total_tax(taxes).value),
            paid = Cents(0),
            credited = Cents(0),
            status = Status.draft,
        })
}

/// invoice moved to status to. Only issued, void and written_off can be
/// reached this way; payments and credit notes settle an invoice.
public function transition(invoice: Invoice, to: Status) -> Invoice
effects { fails<InvoiceError> }
ensures {
    result.value.status == to
    result.value.total == invoice.value.total && result.value.paid == invoice.value.paid
}
fails {
    InvoiceError.illegal_transition(invoice.value.number, invoice.value.status, to) when !can_transition(invoice.value.status, to) || to == Status.paid || to == Status.partially_paid
    InvoiceError.illegal_transition(invoice.value.number, invoice.value.status, to) when to == Status.void && invoice.value.credited.value > 0
}
{
    var fields = invoice.value
    fields.status = to
    return Invoice(fields)
}

/// invoice issued to customer, the customer it is for, who already owes
/// exposure on other invoices. The whole total must fit within the customer's credit.
public function issue(invoice: Invoice, customer: Customer, exposure: Int64) -> Invoice
effects { fails<InvoiceError> }
requires { exposure >= 0 && exposure <= 1_000_000_000_000 }
ensures { result.value.status == Status.issued && result.value.number == invoice.value.number }
fails {
    InvoiceError.illegal_transition(invoice.value.number, invoice.value.status, Status.issued) when invoice.value.status != Status.draft
    credit(_)
}
{
    try check_credit(customer, exposure, invoice.value.total) recover {
        () => {}
        error: CustomerError => {
            fail InvoiceError.credit(error)
        }
    }
    return try transition(invoice, Status.issued)
}

/// invoice with amount paid on it.
public function apply_payment(invoice: Invoice, amount: Cents) -> Invoice
effects { fails<InvoiceError> }
requires { amount.value > 0 }
ensures {
    result.value.paid.value == invoice.value.paid.value + amount.value
    balance_due(result) == balance_due(invoice) - amount.value
    result.value.status == (if balance_due(result) == 0 { Status.paid } else { Status.partially_paid })
}
fails {
    InvoiceError.not_open(invoice.value.number) when !is_open(invoice)
    InvoiceError.over_balance(invoice.value.number, balance_due(invoice)) when amount.value > balance_due(invoice)
}
{
    var fields = invoice.value
    fields.paid = Cents(fields.paid.value + amount.value)
    if fields.paid.value + fields.credited.value == fields.total.value {
        fields.status = Status.paid
    } else {
        fields.status = Status.partially_paid
    }
    return Invoice(fields)
}

/// A credit note for amount off invoice on day, and the invoice with it
/// taken off. The tax given back is the tax's share of the amount,
/// allocated by largest remainder between the net and the tax of the
/// invoice.
public function credit_invoice(invoice: Invoice, amount: Cents, day: Int64, reason: Text) -> (Invoice, CreditNote)
effects { fails<InvoiceError> }
requires { amount.value > 0 }
ensures {
    result.0.value.credited.value == invoice.value.credited.value + amount.value
    result.1.amount == amount && result.1.invoice == invoice.value.number
    result.1.tax_part.value <= invoice.value.tax.value
}
fails {
    InvoiceError.not_open(invoice.value.number) when !is_open(invoice)
    InvoiceError.over_balance(invoice.value.number, balance_due(invoice)) when amount.value > balance_due(invoice)
}
{
    var fields = invoice.value
    let net = fields.total.value - fields.tax.value
    let parts = allocate(amount, [net, fields.tax.value])
    fields.credited = Cents(fields.credited.value + amount.value)
    if fields.paid.value + fields.credited.value == fields.total.value {
        fields.status = Status.paid
    }
    let note = CreditNote { invoice = fields.number, day = day, amount = amount, tax_part = parts[1], reason = reason }
    return (Invoice(fields), note)
}

/// The invoice numbered number.
public function find_invoice(invoices: Map<Int64, Invoice>, number: Int64) -> Invoice
effects { fails<InvoiceError> }
ensures { result == invoices[number] }
fails { InvoiceError.unknown_invoice(number) when get(invoices, number) == Option.none }
{
    return invoices[number]
}

/// customer's open invoices, the one that falls due first first.
public function open_invoices(invoices: Map<Int64, Invoice>, customer: Text) -> List<Invoice>
effects { pure }
ensures {
    all invoice in result { invoice.value.customer == customer && is_open(invoice) }
    length(result) == count (_, invoice) in invoices { invoice.value.customer == customer && is_open(invoice) }
    all i in 1 .. length(result) { !due_before(result[i], result[i - 1]) }
}
{
    var found: List<Invoice> = []
    for (_, invoice) in invoices {
        if invoice.value.customer == customer && is_open(invoice) {
            var placed: List<Invoice> = []
            var done = false
            for existing in found {
                if !done && due_before(invoice, existing) {
                    placed += [invoice]
                    done = true
                }
                placed += [existing]
            }
            if !done {
                placed += [invoice]
            }
            found = placed
        }
    }
    return found
}

/// What customer owes on open invoices.
public function exposure(invoices: Map<Int64, Invoice>, customer: Text) -> Int64
effects { pure }
ensures { result == sum (_, invoice) in invoices { if invoice.value.customer == customer && is_open(invoice) { balance_due(invoice) } else { 0 } } }
{
    var owed = 0
    for (_, invoice) in invoices {
        if invoice.value.customer == customer && is_open(invoice) {
            owed += balance_due(invoice)
        }
    }
    return owed
}

/// Whether invoice charges a late fee rather than goods.
public function is_fee_invoice(invoice: Invoice) -> Bool
effects { pure }
{
    return length(invoice.value.lines) == 1 && invoice.value.lines[0].value.sku == "LATE-FEE"
}

/// An issued invoice numbered number that charges customer a late fee of
/// amount on day for invoice overdue, due at once. Late fees are not taxed.
public function fee_invoice(number: Int64, customer: Text, day: Int64, overdue: Int64, amount: Cents) -> Invoice
effects { pure }
requires {
    number > 0 && overdue > 0
    amount.value > 0 && amount.value <= 2_000_000_000
}
ensures {
    is_fee_invoice(result) && is_open(result)
    result.value.total == amount && result.value.due_day == day
}
{
    let line = InvoiceLine(LineRecord {
            sku = "LATE-FEE",
            description = "late fee on " + format_number(overdue),
            category = TaxCategory.exempt,
            quantity = Quantity(1),
            unit_cents = amount,
            gross = amount,
            discount = Cents(0),
            net = amount,
            tax = Cents(0),
        })
    return Invoice(InvoiceRecord {
            number = number,
            customer = customer,
            issue_day = day,
            due_day = day,
            lines = [line],
            taxes = [],
            subtotal = amount,
            discount = Cents(0),
            tax = Cents(0),
            total = amount,
            paid = Cents(0),
            credited = Cents(0),
            status = Status.issued,
        })
}
