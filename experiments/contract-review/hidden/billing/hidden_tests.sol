module billing.hidden_tests

use billing.collections.AgingRecord
use billing.collections.AgingRow
use billing.collections.Bucket
use billing.collections.DunningState
use billing.collections.FeePolicy
use billing.collections.FeeRecord
use billing.collections.Level
use billing.collections.Reminder
use billing.collections.add_to_bucket
use billing.collections.aging_report
use billing.collections.aging_row
use billing.collections.aging_totals
use billing.collections.bucket_for
use billing.collections.bucket_name
use billing.collections.days_overdue
use billing.collections.empty_row
use billing.collections.late_fee
use billing.collections.level_name
use billing.collections.level_rank
use billing.collections.next_level
use billing.collections.run_dunning
use billing.collections.target_level
use billing.commands.Books
use billing.commands.Command
use billing.commands.ParseError
use billing.commands.consistent
use billing.commands.default_books
use billing.commands.execute
use billing.commands.explain_customer
use billing.commands.explain_invoice
use billing.commands.explain_pricing
use billing.commands.number_at
use billing.commands.parse_commands
use billing.commands.run_script
use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.add_customer
use billing.customers.check_credit
use billing.customers.due_day
use billing.customers.find_customer
use billing.customers.insert_sorted
use billing.customers.new_customer
use billing.customers.set_hold
use billing.invoices.CreditNote
use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.apply_payment
use billing.invoices.balance_due
use billing.invoices.build_invoice
use billing.invoices.can_transition
use billing.invoices.credit_invoice
use billing.invoices.due_before
use billing.invoices.exposure
use billing.invoices.fee_invoice
use billing.invoices.find_invoice
use billing.invoices.format_number
use billing.invoices.invoice_limit
use billing.invoices.is_fee_invoice
use billing.invoices.is_open
use billing.invoices.issue
use billing.invoices.next_number
use billing.invoices.open_invoices
use billing.invoices.status_name
use billing.invoices.transition
use billing.ledger.Account
use billing.ledger.Journal
use billing.ledger.JournalEntry
use billing.ledger.LedgerError
use billing.ledger.Posting
use billing.ledger.account_balance
use billing.ledger.account_name
use billing.ledger.balances
use billing.ledger.chart
use billing.ledger.credit
use billing.ledger.credit_note_postings
use billing.ledger.credit_use_postings
use billing.ledger.debit
use billing.ledger.invoice_postings
use billing.ledger.late_fee_postings
use billing.ledger.make_entry
use billing.ledger.next_entry_id
use billing.ledger.payment_postings
use billing.ledger.post
use billing.ledger.refund_postings
use billing.ledger.reversed
use billing.ledger.trial_balance
use billing.ledger.write_off_postings
use billing.money.BasisPoints
use billing.money.Cents
use billing.money.Rounding
use billing.money.allocate
use billing.money.allocation_limit
use billing.money.apply_rate
use billing.money.divide
use billing.money.format_cents
use billing.money.max_cents
use billing.money.max_of
use billing.money.min_of
use billing.money.zero_pad
use billing.payments.Allocation
use billing.payments.PaymentError
use billing.payments.PaymentOutcome
use billing.payments.Payment
use billing.payments.Strategy
use billing.payments.add_credit
use billing.payments.allocate_payment
use billing.payments.applied_total
use billing.payments.apply_credit
use billing.payments.credit_of
use billing.payments.describe
use billing.payments.exact_match
use billing.payments.refund
use billing.pricing.Discount
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
use billing.pricing.PriceBreak
use billing.pricing.PricingError
use billing.pricing.Product
use billing.pricing.ProductRecord
use billing.pricing.Promo
use billing.pricing.PromoKind
use billing.pricing.PromoRecord
use billing.pricing.Quantity
use billing.pricing.TaxCategory
use billing.pricing.VolumeTier
use billing.pricing.add_product
use billing.pricing.category_name
use billing.pricing.check_promo
use billing.pricing.extended_price
use billing.pricing.find_product
use billing.pricing.find_promo
use billing.pricing.order_discount
use billing.pricing.parse_category
use billing.pricing.promo_amount
use billing.pricing.simple_product
use billing.pricing.unit_price
use billing.pricing.volume_rate
use billing.pricing.with_break
use billing.statements.aging_line
use billing.statements.aging_table
use billing.statements.format_day
use billing.statements.invoice_detail
use billing.statements.invoice_row
use billing.statements.money_column
use billing.statements.pad_left
use billing.statements.pad_right
use billing.statements.reminder_line
use billing.statements.statement
use billing.statements.trial_balance_lines
use billing.tax.TaxLine
use billing.tax.rate_for
use billing.tax.standard_table
use billing.tax.tax_breakdown
use billing.tax.tax_per_line
use billing.tax.taxable
use billing.tax.total_tax

// ---- fixtures ----

function buyer(id: Text, region: Text, limit: Int64, terms: Int64, exempt: Bool) -> Customer
effects { pure }
{
    return try new_customer(id, "Name " + id, region, Cents(limit), terms, exempt) recover {
        made: Customer => made
        CustomerError => {
            unreachable
        }
    }
}

function acme() -> Customer
effects { pure }
{
    return buyer("acme", "CA", 10_000_000, 30, false)
}

function shop() -> Map<Text, Product>
effects { pure }
{
    return [
        "WID": with_break(simple_product("WID", "widget", TaxCategory.standard, Cents(2_500)), 10, Cents(2_200)),
        "BOOK": simple_product("BOOK", "book", TaxCategory.reduced, Cents(1_999)),
        "SVC": simple_product("SVC", "service", TaxCategory.exempt, Cents(10_000)),
        "FOOD": simple_product("FOOD", "food", TaxCategory.zero_rated, Cents(500)),
        "BIG": simple_product("BIG", "machine", TaxCategory.standard, Cents(10_000_000)),
    ]
}

function tiers() -> DiscountPolicy
effects { pure }
{
    return DiscountPolicy(PolicyRecord {
            tiers = [
                VolumeTier { min_subtotal = Cents(100_000), rate = BasisPoints(200) },
                VolumeTier { min_subtotal = Cents(500_000), rate = BasisPoints(500) },
            ],
            cap = BasisPoints(600),
        })
}

function no_cap() -> DiscountPolicy
effects { pure }
{
    return DiscountPolicy(PolicyRecord { tiers = [], cap = BasisPoints(10_000) })
}

function percent(code: Text, rate: Int64, minimum: Int64, stackable: Bool) -> Promo
effects { pure }
{
    return Promo(PromoRecord { code = code, kind = PromoKind.percent_off(BasisPoints(rate)), min_subtotal = Cents(minimum), first_day = 1, last_day = 30, stackable = stackable })
}

function amount_off(code: Text, cents: Int64) -> Promo
effects { pure }
{
    return Promo(PromoRecord { code = code, kind = PromoKind.amount_off(Cents(cents)), min_subtotal = Cents(0), first_day = 1, last_day = 30, stackable = true })
}

function order(sku: Text, quantity: Int64) -> OrderLine
effects { pure }
{
    return OrderLine { sku = sku, quantity = Quantity(quantity) }
}

function draft(number: Int64, customer: Customer, lines: List<OrderLine>, promos: List<Promo>, day: Int64) -> Invoice
effects { pure }
{
    return try build_invoice(number, customer, shop(), tiers(), standard_table(), lines, promos, day) recover {
        made: Invoice => made
        InvoiceError => {
            unreachable
        }
    }
}

function issued(number: Int64, customer: Customer, lines: List<OrderLine>, day: Int64) -> Invoice
effects { pure }
{
    return try transition(draft(number, customer, lines, [], day), Status.issued) recover {
        made: Invoice => made
        InvoiceError => {
            unreachable
        }
    }
}

/// An issued invoice for one BOOK (total 20.59 in CA), due issue day + 30.
function book(number: Int64, customer: Customer, day: Int64) -> Invoice
effects { pure }
{
    return issued(number, customer, [order("BOOK", 1)], day)
}

function fees() -> FeePolicy
effects { pure }
{
    return FeePolicy(FeeRecord { grace_days = 5, rate = BasisPoints(150), minimum = Cents(500), cap = BasisPoints(1_000), interval_days = 30 })
}

function empty_state() -> DunningState
effects { pure }
{
    return DunningState { levels = [:], fees = [:], fee_days = [:] }
}

function row(customer: Text, current: Int64, a: Int64, b: Int64, c: Int64, d: Int64) -> AgingRow
effects { pure }
{
    return AgingRow(AgingRecord { customer = customer, current = current, days_1_30 = a, days_31_60 = b, days_61_90 = c, over_90 = d, total = current + a + b + c + d })
}

function run(words: List<Text>) -> List<Text>
effects { pure }
{
    return try run_script(words) recover {
        out: List<Text> => out
        ParseError => ["parse error"]
    }
}

// ---- money ----

test "divide rounds halves up or to even" {
    divide(15, 10, Rounding.half_up) == 2 && divide(15, 10, Rounding.half_even) == 2 && divide(25, 10, Rounding.half_even) == 2 && divide(5, 10, Rounding.half_even) == 0 && divide(5, 10, Rounding.half_up) == 1 && divide(7, 2, Rounding.down) == 3
}

test "divide just above a half rounds up in every mode but down" {
    divide(151, 100, Rounding.half_even) == 2 && divide(149, 100, Rounding.half_up) == 1 && divide(199, 100, Rounding.down) == 1
}

test "apply_rate on a half cent" {
    apply_rate(Cents(200), BasisPoints(25), Rounding.half_even).value == 0 && apply_rate(Cents(200), BasisPoints(25), Rounding.half_up).value == 1 && apply_rate(Cents(600), BasisPoints(25), Rounding.half_even).value == 2
}

test "apply_rate full and zero rates" {
    apply_rate(Cents(12_345), BasisPoints(10_000), Rounding.down).value == 12_345 && apply_rate(Cents(12_345), BasisPoints(0), Rounding.half_up).value == 0 && apply_rate(Cents(12_345), BasisPoints(725), Rounding.half_up).value == 895
}

test "allocate breaks remainder ties toward the earlier part" {
    allocate(Cents(7), [1, 1, 1, 1]) == [Cents(2), Cents(2), Cents(2), Cents(1)] && allocate(Cents(1), [1, 1]) == [Cents(1), Cents(0)]
}

test "allocate of nothing and with a single weight" {
    allocate(Cents(0), [5, 5]) == [Cents(0), Cents(0)] && allocate(Cents(99), [7]) == [Cents(99)]
}

test "allocate gives zero weights nothing even with leftovers" allocate(Cents(3), [0, 1, 0, 1]) == [Cents(0), Cents(2), Cents(0), Cents(1)]

test "format_cents groups and signs" {
    format_cents(0) == "0.00" && format_cents(99_999) == "999.99" && format_cents(100_005) == "1,000.05" && format_cents(-123_456) == "-1,234.56" && format_cents(100_000_000) == "1,000,000.00"
}

test "zero_pad pads and never truncates" zero_pad(7, 3) == "007" && zero_pad(1_234, 2) == "1234" && zero_pad(0, 0) == "0"

test "min, max and limits" min_of(3, -2) == -2 && max_of(3, -2) == 3 && max_cents() == 100_000_000_000 && allocation_limit() == 2_000_000_000

// ---- customers ----

test "new customers are not on hold and keep their terms" {
    let made = buyer("zed", "OR", 500, 0, true)
    !made.value.on_hold && made.value.terms_days == 0 && made.value.tax_exempt && made.value.name == "Name zed"
}

test "terms below zero are refused, 120 is allowed" {
    let negative = try new_customer("a", "a", "CA", Cents(0), -1, false) recover { made: Customer => false, bad_terms(days) => days == -1, CustomerError => false }
    let longest = try new_customer("a", "a", "CA", Cents(0), 120, false) recover { made: Customer => made.value.terms_days == 120, CustomerError => false }
    negative && longest
}

test "adding a customer twice is refused and changes nothing" {
    var directory: Map<Text, Customer> = [:]
    try add_customer(directory, acme())
    let again = try add_customer(directory, buyer("acme", "NY", 0, 10, false)) recover { () => false, duplicate(id) => id == "acme", CustomerError => false }
    again && directory["acme"].value.region == "CA" && length(directory) == 1
}

test "finding an unknown customer fails" {
    try find_customer(["acme": acme()], "zed") recover { found: Customer => false, unknown(id) => id == "zed", CustomerError => false }
}

test "due day adds the terms" due_day(acme(), 100) == 130 && due_day(buyer("x", "CA", 0, 0, false), 5) == 5

test "a customer on hold fails the credit check even for nothing" {
    var directory = ["acme": acme()]
    try set_hold(directory, "acme", true)
    try check_credit(directory["acme"], 0, Cents(0)) recover { () => false, on_hold(id) => id == "acme", CustomerError => false }
}

test "a cash-only customer may owe nothing" {
    let cash = buyer("cash", "CA", 0, 0, false)
    let none_due = try check_credit(cash, 0, Cents(0)) recover { () => true, CustomerError => false }
    let one_cent = try check_credit(cash, 0, Cents(1)) recover { () => false, over_limit(_, owed, limit) => owed == 1 && limit == 0, CustomerError => false }
    none_due && one_cent
}

test "set_hold on an unknown customer fails, releasing works" {
    var directory = ["acme": acme()]
    let unknown = try set_hold(directory, "nope", true) recover { () => false, unknown(id) => id == "nope", CustomerError => false }
    try set_hold(directory, "acme", true)
    try set_hold(directory, "acme", false)
    unknown && !directory["acme"].value.on_hold
}

test "insert_sorted keeps order" {
    insert_sorted(["b", "d"], "c") == ["b", "c", "d"] && insert_sorted(["b", "d"], "a") == ["a", "b", "d"] && insert_sorted(["b", "d"], "e") == ["b", "d", "e"] && insert_sorted([], "x") == ["x"]
}

// ---- pricing ----

test "a product twice is refused" {
    var catalog = shop()
    try add_product(catalog, simple_product("WID", "other", TaxCategory.reduced, Cents(1))) recover { () => false, duplicate_product(sku) => sku == "WID" && catalog["WID"].value.name == "widget", PricingError => false }
}

test "finding an unknown product fails" {
    try find_product(shop(), "wid") recover { found: Product => false, unknown_product(sku) => sku == "wid", PricingError => false }
}

test "a break between two others is inserted in order" {
    let base = with_break(with_break(simple_product("P", "p", TaxCategory.standard, Cents(1_000)), 10, Cents(900)), 50, Cents(800))
    let added = with_break(base, 20, Cents(850))
    added.value.breaks == [PriceBreak { min_quantity = 10, unit_cents = Cents(900) }, PriceBreak { min_quantity = 20, unit_cents = Cents(850) }, PriceBreak { min_quantity = 50, unit_cents = Cents(800) }]
}

test "a break drops later breaks it undercuts and replaces its own quantity" {
    let base = with_break(with_break(simple_product("P", "p", TaxCategory.standard, Cents(1_000)), 10, Cents(900)), 50, Cents(800))
    let cheaper = with_break(base, 20, Cents(700))
    let replaced = with_break(base, 10, Cents(880))
    length(cheaper.value.breaks) == 2 && unit_price(cheaper, Quantity(60)).value == 700 && replaced.value.breaks[0].unit_cents.value == 880 && length(replaced.value.breaks) == 2
}

test "unit price below, at and above breaks" {
    let base = with_break(with_break(simple_product("P", "p", TaxCategory.standard, Cents(1_000)), 10, Cents(900)), 50, Cents(800))
    unit_price(base, Quantity(1)).value == 1_000 && unit_price(base, Quantity(49)).value == 900 && unit_price(base, Quantity(50)).value == 800
}

test "extended price uses the break price" extended_price(shop()["WID"], Quantity(12)).value == 26_400 && extended_price(shop()["WID"], Quantity(9)).value == 22_500

test "volume rate by tier" {
    volume_rate(tiers(), Cents(99_999)).value == 0 && volume_rate(tiers(), Cents(499_999)).value == 200 && volume_rate(tiers(), Cents(500_000)).value == 500
}

test "promotions are valid on their first and last day only" {
    let promo = percent("P", 1_000, 0, true)
    let last = try check_promo(promo, Cents(1), 30) recover { () => true, PricingError => false }
    let before = try check_promo(promo, Cents(1), 0) recover { () => false, promo_expired(code, day) => code == "P" && day == 0, PricingError => false }
    last && before
}

test "a promotion minimum is checked" {
    try check_promo(percent("P", 1_000, 5_000, true), Cents(4_999), 3) recover { () => false, promo_below_minimum(_, minimum) => minimum == 5_000, PricingError => false }
}

test "promotion amounts" {
    promo_amount(amount_off("A", 500), Cents(300)).value == 300 && promo_amount(percent("P", 1_250, 0, true), Cents(999)).value == 125 && promo_amount(amount_off("A", 500), Cents(800)).value == 500
}

test "finding an unknown promotion fails" {
    try find_promo(["A": amount_off("A", 1)], "B") recover { found: Promo => false, unknown_promo(code) => code == "B", PricingError => false }
}

test "the cap applies to promotions on an invoice" draft(7, acme(), [order("WID", 10), order("BOOK", 2)], [percent("P", 1_000, 0, true)], 3).value.discount.value == 1_559

test "the cap cuts promotions first" {
    let discount = try order_discount(tiers(), Cents(600_000), [percent("P", 1_000, 0, true)], 5)
    discount.value.volume.value == 30_000 && discount.value.promo.value == 6_000 && discount.value.total.value == 36_000 && discount.value.capped
}

test "a promotion minimum applies after the volume discount" {
    try order_discount(tiers(), Cents(100_000), [percent("P", 1_000, 100_000, true)], 5) recover { found: Discount => false, promo_below_minimum(code, minimum) => code == "P" && minimum == 100_000, PricingError => false }
}

test "promotions apply in the order given" {
    let fixed_first = try order_discount(no_cap(), Cents(10_000), [amount_off("A", 500), percent("P", 1_000, 0, true)], 5)
    let percent_first = try order_discount(no_cap(), Cents(10_000), [percent("P", 1_000, 0, true), amount_off("A", 500)], 5)
    fixed_first.value.total.value == 1_450 && percent_first.value.total.value == 1_500 && !fixed_first.value.capped
}

test "one solo promotion alone is fine" {
    let discount = try order_discount(no_cap(), Cents(10_000), [percent("S", 1_000, 0, false)], 5)
    discount.value.promo.value == 1_000 && discount.value.volume.value == 0
}

test "category names round trip" {
    category_name(TaxCategory.zero_rated) == "zero" && parse_category("zero") == Option.some(TaxCategory.zero_rated) && parse_category("zero_rated") == Option.none && parse_category("exempt") == Option.some(TaxCategory.exempt)
}

// ---- tax ----

test "only standard and reduced are taxable" taxable(TaxCategory.reduced) && !taxable(TaxCategory.exempt) && !taxable(TaxCategory.zero_rated)

test "a region's own zero rate beats the wildcard" {
    let table = standard_table()
    length(table.value.rules) == 8 && rate_for(table, "OR", TaxCategory.standard).value == 0 && rate_for(table, "NY", TaxCategory.reduced).value == 400 && rate_for(table, "TX", TaxCategory.reduced).value == 250 && rate_for(table, "CA", TaxCategory.exempt).value == 0
}

test "breakdown groups by category in first-seen order" {
    let breakdown = tax_breakdown(standard_table(), "CA", false, [(TaxCategory.reduced, Cents(1_000)), (TaxCategory.standard, Cents(2_000)), (TaxCategory.reduced, Cents(500))])
    breakdown == [TaxLine { category = TaxCategory.reduced, rate = BasisPoints(300), base = Cents(1_500), tax = Cents(45) }, TaxLine { category = TaxCategory.standard, rate = BasisPoints(725), base = Cents(2_000), tax = Cents(145) }]
}

test "breakdown of nothing is empty and totals zero" length(tax_breakdown(standard_table(), "CA", false, [])) == 0 && total_tax([]).value == 0

test "total tax adds every line" {
    let breakdown = tax_breakdown(standard_table(), "NY", false, [(TaxCategory.standard, Cents(10_000)), (TaxCategory.reduced, Cents(10_000)), (TaxCategory.exempt, Cents(10_000))])
    total_tax(breakdown).value == 1_288 && length(breakdown) == 3
}

test "tax per line shares a category's tax by largest remainder" {
    let lines = [(TaxCategory.standard, Cents(1_000)), (TaxCategory.standard, Cents(3_000)), (TaxCategory.reduced, Cents(500))]
    let breakdown = tax_breakdown(standard_table(), "CA", false, lines)
    tax_per_line(breakdown, lines) == [Cents(73), Cents(217), Cents(15)]
}

// ---- invoices ----

test "an invoice prices lines at break prices and taxes per category" {
    let made = draft(7, acme(), [order("WID", 10), order("BOOK", 2)], [], 3)
    made.value.subtotal.value == 25_998 && made.value.tax.value == 1_715 && made.value.total.value == 27_713 && made.value.lines[0].value.unit_cents.value == 2_200 && made.value.due_day == 33 && made.value.status == Status.draft
}

test "an order discount is shared over lines before tax" {
    let made = draft(7, acme(), [order("WID", 10), order("BOOK", 2)], [percent("P", 500, 0, true)], 3)
    made.value.discount.value == 1_300 && made.value.lines[0].value.discount.value == 1_100 && made.value.lines[1].value.discount.value == 200 && made.value.tax.value == 1_629 && made.value.total.value == 26_327
}

test "an exempt customer is billed no tax" {
    let made = draft(1, buyer("ngo", "NY", 0, 10, true), [order("WID", 1), order("BOOK", 1)], [], 1)
    made.value.tax.value == 0 && length(made.value.taxes) == 2 && made.value.total.value == 4_499
}

test "exempt and zero-rated products carry no tax" {
    let made = draft(1, acme(), [order("SVC", 1), order("FOOD", 2)], [], 1)
    made.value.tax.value == 0 && made.value.total.value == 11_000
}

test "an invoice over the limit is refused" {
    try build_invoice(1, acme(), shop(), tiers(), standard_table(), [order("BIG", 101)], [], 1) recover { made: Invoice => false, too_large(subtotal) => subtotal == 1_010_000_000 && subtotal > invoice_limit(), InvoiceError => false }
}

test "an invoice at the limit is accepted" {
    let made = draft(1, buyer("big", "OR", 0, 0, false), [order("BIG", 100)], [], 1)
    made.value.subtotal.value == 1_000_000_000 && made.value.discount.value == 50_000_000
}

test "a bad promotion stops the invoice" {
    try build_invoice(1, acme(), shop(), tiers(), standard_table(), [order("WID", 1)], [percent("P", 1_000, 0, true)], 31) recover { made: Invoice => false, pricing(error) => error == PricingError.promo_expired("P", 31), InvoiceError => false }
}

test "status names" status_name(Status.partially_paid) == "part-paid" && status_name(Status.written_off) == "written-off" && status_name(Status.void) == "void"

test "the transition table" {
    can_transition(Status.issued, Status.void) && !can_transition(Status.partially_paid, Status.void) && !can_transition(Status.draft, Status.paid) && !can_transition(Status.written_off, Status.issued) && can_transition(Status.partially_paid, Status.written_off) && !can_transition(Status.issued, Status.issued)
}

test "transition refuses to mark an invoice paid" {
    try transition(book(1, acme(), 1), Status.paid) recover { made: Invoice => false, illegal_transition(number, from, to) => number == 1 && from == Status.issued && to == Status.paid, InvoiceError => false }
}

test "a credited invoice cannot be voided" {
    let credited = try credit_invoice(book(1, acme(), 1), Cents(100), 2, "x")
    try transition(credited.0, Status.void) recover { made: Invoice => false, illegal_transition(_, _, _) => true, InvoiceError => false }
}

test "a draft can be voided and an issued invoice written off" {
    let voided = try transition(draft(1, acme(), [order("BOOK", 1)], [], 1), Status.void)
    let written = try transition(book(2, acme(), 1), Status.written_off)
    voided.value.status == Status.void && written.value.status == Status.written_off && !is_open(written)
}

test "issue checks status and credit" {
    let made = draft(1, acme(), [order("BOOK", 1)], [], 1)
    let ok = try issue(made, acme(), 0) recover { done: Invoice => done.value.status == Status.issued, InvoiceError => false }
    let twice = try issue(book(1, acme(), 1), acme(), 0) recover { done: Invoice => false, illegal_transition(_, from, to) => from == Status.issued && to == Status.issued, InvoiceError => false }
    let over = try issue(made, buyer("small", "CA", 2_000, 0, false), 0) recover { done: Invoice => false, credit(error) => error == CustomerError.over_limit("small", 2_059, 2_000), InvoiceError => false }
    ok && twice && over
}

test "a full payment settles the invoice" {
    let paid = try apply_payment(book(1, acme(), 1), Cents(2_059))
    paid.value.status == Status.paid && balance_due(paid) == 0 && !is_open(paid)
}

test "a draft or settled invoice cannot be paid" {
    let on_draft = try apply_payment(draft(1, acme(), [order("BOOK", 1)], [], 1), Cents(1)) recover { made: Invoice => false, not_open(number) => number == 1, InvoiceError => false }
    let settled = try apply_payment(book(2, acme(), 1), Cents(2_059))
    let again = try apply_payment(settled, Cents(1)) recover { made: Invoice => false, not_open(number) => number == 2, InvoiceError => false }
    on_draft && again
}

test "a credit note for the whole balance settles the invoice" {
    let credited = try credit_invoice(book(1, acme(), 1), Cents(2_059), 4, "returned")
    credited.0.value.status == Status.paid && credited.1.tax_part.value == 60 && credited.1.reason == "returned" && credited.1.day == 4
}

test "a credit note over the balance is refused" {
    let part = try apply_payment(book(1, acme(), 1), Cents(2_000))
    try credit_invoice(part, Cents(60), 2, "x") recover { made: (Invoice, CreditNote) => false, over_balance(_, left) => left == 59, InvoiceError => false }
}

test "finding an unknown invoice fails" {
    try find_invoice([1: book(1, acme(), 1)], 2) recover { found: Invoice => false, unknown_invoice(number) => number == 2, InvoiceError => false }
}

test "open invoices by due day, then issue day, then number" {
    let quick = buyer("acme", "CA", 0, 0, false)
    let invoices = [1: book(1, acme(), 10), 2: book(2, quick, 40), 3: book(3, quick, 35), 4: book(4, acme(), 5), 5: book(5, quick, 35)]
    var numbers: List<Int64> = []
    for invoice in open_invoices(invoices, "acme") {
        numbers += [invoice.value.number]
    }
    numbers == [4, 3, 5, 1, 2]
}

test "due_before ties fall to the number" {
    due_before(book(1, acme(), 5), book(2, acme(), 5)) && !due_before(book(2, acme(), 5), book(1, acme(), 5)) && !due_before(book(1, acme(), 5), book(1, acme(), 5))
}

test "exposure counts only open invoices of the customer" {
    let paid = try apply_payment(book(2, acme(), 1), Cents(2_059))
    let invoices = [1: book(1, acme(), 1), 2: paid, 3: book(3, buyer("zed", "CA", 0, 0, false), 1), 4: draft(4, acme(), [order("WID", 1)], [], 1)]
    exposure(invoices, "acme") == 2_059
}

test "next number follows the highest" next_number([:]) == 1 && next_number([3: book(3, acme(), 1), 1: book(1, acme(), 1)]) == 4

test "invoice numbers" format_number(1_234_567) == "INV-1234567" && format_number(0) == "INV-000000" && format_number(7) == "INV-000007"

test "a fee invoice is open, untaxed and due at once" {
    let fee = fee_invoice(9, "acme", 50, 1, Cents(500))
    is_fee_invoice(fee) && is_open(fee) && fee.value.due_day == 50 && fee.value.tax.value == 0 && fee.value.lines[0].value.description == "late fee on INV-000001" && !is_fee_invoice(book(1, acme(), 1))
}

// ---- payments ----

test "applied total" applied_total(PaymentOutcome { allocations = [Allocation { invoice = 1, amount = Cents(5) }, Allocation { invoice = 2, amount = Cents(7) }], unapplied = Cents(3) }).value == 12

test "exact match picks the oldest equal balance" {
    let invoices = [5: book(5, acme(), 20), 3: book(3, acme(), 10), 4: issued(4, acme(), [order("WID", 1)], 1)]
    exact_match(invoices, "acme", Cents(2_059)) == Option.some(3) && exact_match(invoices, "acme", Cents(2_060)) == Option.none
}

test "a payment covers older invoices fully before newer" {
    var invoices = [1: book(1, acme(), 10), 2: book(2, acme(), 5), 3: book(3, acme(), 20)]
    let outcome = allocate_payment(invoices, "acme", Cents(3_000), Strategy.oldest_first)
    outcome.allocations == [Allocation { invoice = 2, amount = Cents(2_059) }, Allocation { invoice = 1, amount = Cents(941) }] && invoices[1].value.status == Status.partially_paid && invoices[3].value.paid.value == 0
}

test "without open invoices the whole payment is unapplied" {
    var invoices = [1: book(1, buyer("zed", "CA", 0, 0, false), 1)]
    let outcome = allocate_payment(invoices, "acme", Cents(500), Strategy.exact_then_oldest)
    length(outcome.allocations) == 0 && outcome.unapplied.value == 500
}

test "an exact payment skips the oldest invoice" {
    var invoices = [1: issued(1, acme(), [order("WID", 1)], 1), 2: book(2, acme(), 9)]
    let oldest = allocate_payment(invoices, "acme", Cents(2_059), Strategy.oldest_first)
    var again = [1: issued(1, acme(), [order("WID", 1)], 1), 2: book(2, acme(), 9)]
    let exact = allocate_payment(again, "acme", Cents(2_059), Strategy.exact_then_oldest)
    oldest.allocations[0].invoice == 1 && exact.allocations[0].invoice == 2 && again[2].value.status == Status.paid
}

test "credit of an unknown customer is zero and adding zero stores nothing" {
    var credits: Map<Text, Cents> = [:]
    add_credit(credits, "acme", Cents(0))
    let before = length(credits) == 0 && credit_of(credits, "acme").value == 0
    add_credit(credits, "acme", Cents(250))
    add_credit(credits, "acme", Cents(50))
    before && credits["acme"].value == 300
}

test "credit is used on open invoices and the rest kept" {
    var invoices = [1: book(1, acme(), 1)]
    var credits = ["acme": Cents(3_000)]
    let outcome = apply_credit(invoices, credits, "acme")
    outcome.unapplied.value == 941 && credits["acme"].value == 941 && invoices[1].value.status == Status.paid
}

test "credit used up is removed, and no credit does nothing" {
    var invoices = [1: book(1, acme(), 1)]
    var credits = ["acme": Cents(1_000), "zed": Cents(5)]
    apply_credit(invoices, credits, "acme")
    let nothing = apply_credit(invoices, credits, "bob")
    keys(credits) == ["zed"] && balance_due(invoices[1]) == 1_059 && length(nothing.allocations) == 0
}

test "refunds" {
    var credits = ["acme": Cents(500)]
    let zero = try refund(credits, "acme", Cents(0)) recover { left: Cents => false, zero_amount() => true, PaymentError => false }
    let part = try refund(credits, "acme", Cents(200))
    let rest = try refund(credits, "acme", Cents(300))
    zero && part.value == 300 && rest.value == 0 && length(credits) == 0
}

test "describe allocations" {
    describe(PaymentOutcome { allocations = [], unapplied = Cents(5) }) == "none" && describe(PaymentOutcome { allocations = [Allocation { invoice = 1, amount = Cents(10_000) }, Allocation { invoice = 3, amount = Cents(500) }], unapplied = Cents(0) }) == "INV-000001 100.00, INV-000003 5.00"
}

// ---- ledger ----

test "the chart and account names" {
    length(chart()) == 8 && chart()[0] == Account.cash && chart()[7] == Account.bad_debt && account_name(Account.tax_payable) == "tax-payable" && account_name(Account.customer_credit) == "customer-credit"
}

test "zero amounts are not posted" {
    let postings = credit(debit([], Account.cash, 0), Account.revenue, 0)
    length(postings) == 0 && length(debit([], Account.cash, 5)) == 1
}

test "reversing swaps sides" {
    let flipped = reversed(credit(debit([], Account.cash, 5), Account.revenue, 5))
    flipped[0].value.credit.value == 5 && flipped[0].value.account == Account.cash && flipped[1].value.debit.value == 5
}

test "an unbalanced or one-sided entry is refused" {
    let journal = Journal { entries = [] }
    let unbalanced = try make_entry(journal, 1, "x", credit(debit([], Account.cash, 5), Account.revenue, 4)) recover { made: JournalEntry => false, unbalanced(debits, credits) => debits == 5 && credits == 4, LedgerError => false }
    let single = try make_entry(journal, 1, "x", debit([], Account.cash, 5)) recover { made: JournalEntry => false, too_few_postings(count) => count == 1, LedgerError => false }
    unbalanced && single
}

test "posting numbers entries in order" {
    var journal = Journal { entries = [] }
    let entry1 = try make_entry(journal, 1, "a", refund_postings(Cents(5)))
    post(journal, entry1)
    let second = try make_entry(journal, 2, "b", late_fee_postings(Cents(7)))
    post(journal, second)
    second.value.id == 2 && next_entry_id(journal) == 3 && length(journal.entries) == 2
}

test "invoice postings by account" {
    let made = draft(1, acme(), [order("WID", 10), order("BOOK", 2)], [percent("P", 500, 0, true)], 3)
    let postings = invoice_postings(made)
    postings[0].value.account == Account.receivable && postings[0].value.debit.value == 26_327 && postings[1].value.account == Account.discounts && postings[1].value.debit.value == 1_300 && postings[2].value.credit.value == 25_998 && postings[3].value.credit.value == 1_629
}

test "payment postings split applied and unapplied" {
    let both = payment_postings(Cents(700), Cents(300))
    let exact = payment_postings(Cents(700), Cents(0))
    length(both) == 3 && both[0].value.debit.value == 1_000 && both[2].value.account == Account.customer_credit && length(exact) == 2
}

test "credit note postings reverse revenue and tax" {
    let postings = credit_note_postings(CreditNote { invoice = 1, day = 2, amount = Cents(1_030), tax_part = Cents(30), reason = "x" })
    postings[0].value.account == Account.revenue && postings[0].value.debit.value == 1_000 && postings[1].value.account == Account.tax_payable && postings[2].value.credit.value == 1_030
}

test "credit use, refund, fee and write-off postings" {
    credit_use_postings(Cents(5))[0].value.account == Account.customer_credit && refund_postings(Cents(5))[1].value.account == Account.cash && late_fee_postings(Cents(5))[1].value.account == Account.late_fees && write_off_postings(Cents(5))[0].value.account == Account.bad_debt && length(write_off_postings(Cents(0))) == 0
}

test "balances and the trial balance" {
    var journal = Journal { entries = [] }
    let entry2 = try make_entry(journal, 1, "inv", invoice_postings(book(1, acme(), 1)))
    post(journal, entry2)
    let entry3 = try make_entry(journal, 2, "pay", payment_postings(Cents(2_059), Cents(41)))
    post(journal, entry3)
    let trial = trial_balance(journal)
    account_balance(journal, Account.receivable) == 0 && account_balance(journal, Account.cash) == 2_100 && keys(balances(journal)) == [Account.cash, Account.receivable, Account.revenue, Account.tax_payable, Account.customer_credit] && length(trial.rows) == 4 && trial.total_debit == 2_100 && trial.total_credit == 2_100
}

// ---- collections ----

test "days overdue" days_overdue(book(1, acme(), 10), 40) == 0 && days_overdue(book(1, acme(), 10), 41) == 1

test "bucket boundaries" {
    bucket_for(1) == Bucket.days_1_30 && bucket_for(60) == Bucket.days_31_60 && bucket_for(61) == Bucket.days_61_90 && bucket_for(90) == Bucket.days_61_90 && bucket_name(Bucket.over_90) == "90+" && bucket_name(Bucket.days_1_30) == "1-30"
}

test "rows add up by bucket" {
    let added = add_to_bucket(add_to_bucket(empty_row("acme"), Bucket.days_31_60, 5), Bucket.days_31_60, 7)
    added.value.days_31_60 == 12 && added.value.total == 12 && empty_row("x").value.total == 0
}

test "an aging row by bucket" {
    let invoices = [1: book(1, acme(), 0), 2: book(2, acme(), 40), 3: book(3, acme(), 100), 4: book(4, buyer("zed", "CA", 0, 0, false), 0)]
    let aged = aging_row(invoices, "acme", 110)
    aged.value.over_90 == 0 && aged.value.days_61_90 == 2_059 && aged.value.days_31_60 == 2_059 && aged.value.current == 2_059 && aged.value.total == 6_177
}

test "the aging report is sorted by customer and skips settled customers" {
    let paid = try apply_payment(book(3, buyer("mid", "CA", 0, 0, false), 1), Cents(2_059))
    let invoices = [1: book(1, buyer("zed", "CA", 0, 0, false), 1), 2: book(2, acme(), 1), 3: paid]
    let rows = aging_report(invoices, 50)
    length(rows) == 2 && rows[0].value.customer == "acme" && rows[1].value.customer == "zed" && rows[1].value.days_31_60 == 2_059
}

test "aging totals" {
    let total = aging_totals([row("a", 1, 2, 3, 4, 5), row("b", 10, 0, 0, 0, 1)])
    total.value.customer == "TOTAL" && total.value.current == 11 && total.value.over_90 == 6 && total.value.total == 26
}

test "levels and their names" level_rank(Level.final_notice) == 3 && level_name(Level.final_notice) == "final" && level_name(Level.collections) == "collections"

test "target level thresholds" {
    target_level(0) == Level.none && target_level(14) == Level.friendly && target_level(15) == Level.firm && target_level(44) == Level.firm && target_level(45) == Level.final_notice && target_level(74) == Level.final_notice && target_level(75) == Level.collections
}

test "a level never steps back while overdue" next_level(Level.collections, 3) == Level.collections && next_level(Level.friendly, 10) == Level.friendly

test "no late fee within grace, then the minimum" {
    let invoice = book(1, acme(), 0)
    late_fee(invoice, fees(), Cents(0), Option.none, 35).value == 0 && late_fee(invoice, fees(), Cents(0), Option.none, 36).value == 205
}

test "a late fee waits the interval and stops at the cap" {
    let invoice = issued(1, acme(), [order("WID", 40)], 0)
    let first = late_fee(invoice, fees(), Cents(0), Option.none, 40)
    let soon = late_fee(invoice, fees(), first, Option.some(40), 69)
    let later = late_fee(invoice, fees(), Cents(9_000), Option.some(40), 70)
    first.value == 1_416 && soon.value == 0 && later.value == 438
}

test "a percentage fee is used when it is above the minimum" late_fee(issued(1, acme(), [order("BIG", 1)], 0), fees(), Cents(0), Option.none, 100).value == 152_831

test "dunning escalates, charges and orders reminders" {
    var state = empty_state()
    let invoices = [1: book(1, acme(), 10), 2: book(2, acme(), 0), 3: book(3, acme(), 0), 4: book(4, acme(), 60)]
    let reminders = run_dunning(invoices, state, fees(), 50)
    length(reminders) == 3 && reminders[0].invoice == 2 && reminders[1].invoice == 3 && reminders[2].invoice == 1 && reminders[0].level == Level.friendly && reminders[0].fee.value == 205 && reminders[2].fee.value == 205 && state.fee_days[2] == 50 && get(state.levels, 4) == Option.none
}

test "a second dunning run escalates one level and charges no fee early" {
    var state = empty_state()
    let invoices = [1: book(1, acme(), 0)]
    run_dunning(invoices, state, fees(), 80)
    let second = run_dunning(invoices, state, fees(), 90)
    length(second) == 1 && second[0].level == Level.firm && second[0].fee.value == 0 && state.fees[1].value == 205
}

test "dunning forgets an invoice once it is paid" {
    var state = empty_state()
    run_dunning([1: book(1, acme(), 0)], state, fees(), 80)
    let paid = try apply_payment(book(1, acme(), 0), Cents(2_059))
    let after = run_dunning([1: paid], state, fees(), 90)
    length(after) == 0 && length(state.levels) == 0 && state.fees[1].value == 205
}

// ---- statements ----

test "padding" pad_left("ab", 4) == "  ab" && pad_right("ab", 4) == "ab  " && pad_left("abcdef", 3) == "abcdef" && format_day(7) == "day 7" && money_column(-5) == "       -0.05"

test "an invoice row shows lateness" {
    invoice_row(book(1, acme(), 10), 45) == "INV-000001  day 10    day 40           20.59        0.00       20.59  issued (5 days late)" && invoice_row(book(1, acme(), 10), 40) == "INV-000001  day 10    day 40           20.59        0.00       20.59  issued"
}

test "an aging line and table" {
    let table = aging_table([row("acme", 100, 0, 0, 0, 250)])
    aging_line(row("acme", 100, 0, 0, 0, 250)) == "acme              1.00        0.00        0.00        0.00        2.50        3.50" && length(table) == 3 && table[2] == "TOTAL             1.00        0.00        0.00        0.00        2.50        3.50"
}

test "a statement without invoices" {
    statement(acme(), [:], [], 500, 10) == ["STATEMENT Name acme (acme) on day 10", "terms net 30, credit limit 100,000.00", "no invoices", "aging current 0.00 | 1-30 0.00 | 31-60 0.00 | 61-90 0.00 | 90+ 0.00", "credit on account 5.00", "amount due 0.00"]
}

test "a statement lists payments and nets credit from the amount due" {
    let lines = statement(acme(), [2: book(2, acme(), 5), 1: book(1, acme(), 9)], [Payment { customer = "acme", day = 3, amount = Cents(100), applied = Cents(0) }, Payment { customer = "zed", day = 3, amount = Cents(1), applied = Cents(0) }], 59, 20)
    length(lines) == 9 && lines[3] == "INV-000002  day 5     day 35           20.59        0.00       20.59  issued" && lines[5] == "payment day 3 1.00" && lines[8] == "amount due 40.59"
}

test "statements leave out drafts and void invoices" {
    let voided = try transition(draft(3, acme(), [order("BOOK", 1)], [], 1), Status.void)
    let lines = statement(acme(), [3: voided, 4: draft(4, acme(), [order("BOOK", 1)], [], 1)], [], 0, 5)
    lines[2] == "no invoices"
}

test "invoice detail" {
    let lines = invoice_detail(draft(7, acme(), [order("WID", 10), order("BOOK", 2)], [percent("P", 500, 0, true)], 3))
    length(lines) == 9 && lines[0] == "INV-000007 acme draft issued day 3 due day 33" && lines[1] == "  WID           10 x 22.00 = 220.00 less 11.00" && lines[3] == "  tax standard 725bp on 209.00 = 15.15" && lines[8] == "  total 263.27"
}

test "a reminder line" {
    let reminder = Reminder { invoice = 3, customer = "acme", level = Level.firm, days_overdue = 20, balance = 2_059, fee = Cents(0) }
    reminder_line(reminder) == "remind acme INV-000003 firm 20 days, balance 20.59"
}

test "trial balance lines" {
    var journal = Journal { entries = [] }
    let entry4 = try make_entry(journal, 1, "inv", late_fee_postings(Cents(500)))
    post(journal, entry4)
    trial_balance_lines(trial_balance(journal)) == ["receivable              5.00        0.00", "late-fees               0.00        5.00", "total                   5.00        5.00"]
}

// ---- commands ----

test "number_at rejects negatives and words" {
    let negative = try number_at(["-1"], 0) recover { n: Int64 => false, bad_number(position, text) => position == 1 && text == "-1", ParseError => false }
    let missing = try number_at([], 2) recover { n: Int64 => false, missing_value(position) => position == 3, ParseError => false }
    negative && missing
}

test "parse errors point at the word" {
    let unknown = try parse_commands(["trial", "frobnicate"]) recover { found: List<Command> => false, unknown_command(position, text) => position == 2 && text == "frobnicate", ParseError => false }
    let choice = try parse_commands(["customer", "a", "CA", "1", "1", "maybe"]) recover { found: List<Command> => false, bad_choice(position, _) => position == 6, ParseError => false }
    let category = try parse_commands(["product", "X", "luxury", "100"]) recover { found: List<Command> => false, bad_choice(position, text) => position == 3 && text == "luxury", ParseError => false }
    unknown && choice && category
}

test "an invoice command collects lines and promotions" {
    let commands = try parse_commands(["invoice", "acme", "4", "WID", "2", "with", "P", "BOOK", "1", "end", "trial"])
    commands == [Command.invoice("acme", 4, [("WID", 2), ("BOOK", 1)], ["P"]), Command.trial]
}

test "default books are empty and consistent" {
    let books = default_books()
    consistent(books) && length(books.payments) == 0 && books.fees.value.grace_days == 5 && length(books.policy.value.tiers) == 2
}

test "explanations" {
    explain_customer(CustomerError.over_limit("a", 150, 100)) == "customer a would owe 1.50 over a limit of 1.00" && explain_pricing(PricingError.promo_not_stackable("X")) == "promotion X cannot be combined" && explain_invoice(InvoiceError.illegal_transition(2, Status.paid, Status.void)) == "INV-000002 cannot go from paid to void"
}

test "execute refuses a product with no price" {
    var books = default_books()
    execute(books, Command.add_product("X", TaxCategory.standard, 0)) == ["rejected product X: the price must be from 0.01 to 100,000.00"] && length(books.catalog) == 0
}

test "execute keeps the books consistent through an invoice" {
    var books = default_books()
    execute(books, Command.add_customer("acme", "NY", 100_000, 15, false))
    execute(books, Command.add_product("WID", TaxCategory.standard, 1_000))
    let out = execute(books, Command.invoice("acme", 2, [("WID", 3)], []))
    out == ["issued INV-000001 to acme total 32.66 due day 17"] && consistent(books) && length(books.journal.entries) == 1
}

test "an unknown promotion code rejects the invoice" {
    var books = default_books()
    execute(books, Command.add_customer("acme", "NY", 100_000, 15, false))
    execute(books, Command.add_product("WID", TaxCategory.standard, 1_000))
    execute(books, Command.invoice("acme", 2, [("WID", 3)], ["NOPE"])) == ["rejected invoice for acme: no promotion NOPE"] && length(books.invoices) == 0
}

test "a zero quantity rejects the invoice" {
    run(["customer", "a", "CA", "100000", "0", "taxable", "product", "W", "standard", "100", "invoice", "a", "1", "W", "0", "end"])[2] == "rejected invoice for a: a subtotal of 0.00 is too large for one invoice"
}

test "write-off posts bad debt and closes the invoice" {
    let out = run(["customer", "a", "CA", "100000", "0", "exempt", "product", "W", "standard", "1000", "invoice", "a", "1", "W", "1", "end", "pay", "a", "400", "2", "writeoff", "1", "9", "aging", "9", "trial"])
    out[4] == "wrote off 6.00 on INV-000001" && length(out) == 11 && out[7] == "cash                    4.00        0.00" && out[9] == "bad-debt                6.00        0.00"
}

test "a credit note via commands" {
    let out = run(["customer", "a", "CA", "100000", "0", "taxable", "product", "W", "standard", "1000", "invoice", "a", "1", "W", "1", "end", "credit", "1", "1073", "2", "credit", "1", "1", "3"])
    out[3] == "credited 10.73 on INV-000001, tax 0.73, balance 0.00" && out[4] == "rejected credit: INV-000001 is not open"
}

test "breaks and promotions via commands" {
    let out = run(["customer", "a", "OR", "1000000", "10", "taxable", "product", "W", "standard", "1000", "break", "W", "5", "900", "break", "W", "5", "950", "promo", "HALF", "percent", "5000", "0", "1", "9", "solo", "invoice", "a", "3", "W", "5", "with", "HALF", "end"])
    out[2] == "break W from 5 at 9.00" && out[3] == "rejected break for W: it must lower the price of at least 2 units" && out[5] == "issued INV-000001 to a total 36.00 due day 13"
}
