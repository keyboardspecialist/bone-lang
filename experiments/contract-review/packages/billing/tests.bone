module billing.tests

use billing.collections.Level
use billing.collections.bucket_for
use billing.collections.Bucket
use billing.collections.next_level
use billing.commands.Command
use billing.commands.ParseError
use billing.commands.parse_commands
use billing.commands.run_script
use billing.customers.CustomerError
use billing.customers.Customer
use billing.customers.check_credit
use billing.customers.new_customer
use billing.invoices.InvoiceError
use billing.invoices.Invoice
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.apply_payment
use billing.invoices.balance_due
use billing.invoices.build_invoice
use billing.invoices.can_transition
use billing.invoices.credit_invoice
use billing.invoices.format_number
use billing.invoices.transition
use billing.ledger.invoice_postings
use billing.money.BasisPoints
use billing.money.Cents
use billing.money.Rounding
use billing.money.allocate
use billing.money.apply_rate
use billing.money.divide
use billing.money.format_cents
use billing.payments.PaymentError
use billing.payments.Strategy
use billing.payments.allocate_payment
use billing.payments.refund
use billing.pricing.Discount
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
use billing.pricing.order_discount
use billing.pricing.simple_product
use billing.pricing.unit_price
use billing.pricing.with_break
use billing.tax.rate_for
use billing.tax.standard_table
use billing.tax.tax_breakdown

function customer(id: Text, region: Text, limit: Int64) -> Customer effects { pure } {
    return try new_customer(id, id, region, Cents(limit), 30, false) recover { made: Customer => made, CustomerError => { unreachable } }
}

function catalog() -> Map<Text, Product> effects { pure } {
    return ["WID": with_break(simple_product("WID", "widget", TaxCategory.standard, Cents(2_500)), 10, Cents(2_200)), "BOOK": simple_product("BOOK", "book", TaxCategory.reduced, Cents(1_999))]
}

function policy() -> DiscountPolicy effects { pure } {
    return DiscountPolicy(PolicyRecord { tiers = [VolumeTier { min_subtotal = Cents(100_000), rate = BasisPoints(200) }], cap = BasisPoints(1_000) })
}

function invoice(number: Int64, buyer: Customer, order: List<OrderLine>, day: Int64) -> Invoice effects { pure } {
    let draft = try build_invoice(number, buyer, catalog(), policy(), standard_table(), order, [], day) recover { made: Invoice => made, InvoiceError => { unreachable } }
    return try transition(draft, Status.issued) recover { made: Invoice => made, InvoiceError => { unreachable } }
}

function line(sku: Text, quantity: Int64) -> OrderLine effects { pure } {
    return OrderLine { sku = sku, quantity = Quantity(quantity) }
}

test "half up and half even differ only on exact halves" divide(25, 10, Rounding.half_up) == 3 && divide(25, 10, Rounding.half_even) == 2 && divide(35, 10, Rounding.half_even) == 4 && divide(26, 10, Rounding.half_even) == 3

test "rounding down drops the fraction" divide(29, 10, Rounding.down) == 2 && divide(0, 7, Rounding.half_up) == 0

test "a rate of an amount rounds half up" apply_rate(Cents(1_050), BasisPoints(1_000), Rounding.half_up).value == 105 && apply_rate(Cents(5), BasisPoints(1_000), Rounding.half_up).value == 1

test "allocation keeps every cent" allocate(Cents(100), [1, 1, 1]) == [Cents(34), Cents(33), Cents(33)]

test "allocation gives leftovers to the largest remainders" allocate(Cents(10), [3, 3, 4]) == [Cents(3), Cents(3), Cents(4)] && allocate(Cents(5), [0, 2, 1]) == [Cents(0), Cents(3), Cents(2)]

test "money is printed with thousands" format_cents(123_456_789) == "1,234,567.89" && format_cents(-5) == "-0.05" && format_cents(100_000) == "1,000.00"

test "terms over 120 days are refused" try new_customer("a", "a", "CA", Cents(0), 121, false) recover { made: Customer => false, bad_terms(days) => days == 121, CustomerError => false }

test "the credit limit itself may be reached" {
    let buyer = customer("acme", "CA", 10_000)
    let fits = try check_credit(buyer, 9_000, Cents(1_000)) recover { () => true, CustomerError => false }
    let over = try check_credit(buyer, 9_000, Cents(1_001)) recover { () => false, over_limit(_, owed, limit) => owed == 10_001 && limit == 10_000, CustomerError => false }
    fits && over
}

test "price breaks apply from their quantity" {
    let widget = catalog()["WID"]
    unit_price(widget, Quantity(9)).value == 2_500 && unit_price(widget, Quantity(10)).value == 2_200
}

test "a lower break replaces those it undercuts" {
    let widget = with_break(with_break(catalog()["WID"], 50, Cents(2_000)), 20, Cents(1_900))
    length(widget.value.breaks) == 2 && unit_price(widget, Quantity(60)).value == 1_900
}

test "the volume discount starts at its tier" {
    let below = try order_discount(policy(), Cents(99_999), [], 1)
    let at = try order_discount(policy(), Cents(100_000), [], 1)
    below.value.total.value == 0 && at.value.total.value == 2_000
}

test "regional rates fall back to the wildcard" {
    let table = standard_table()
    rate_for(table, "CA", TaxCategory.standard).value == 725 && rate_for(table, "TX", TaxCategory.standard).value == 500 && rate_for(table, "CA", TaxCategory.zero_rated).value == 0
}

test "tax is rounded once per category" {
    let breakdown = tax_breakdown(standard_table(), "CA", false, [(TaxCategory.standard, Cents(10)), (TaxCategory.standard, Cents(10)), (TaxCategory.reduced, Cents(100))])
    length(breakdown) == 2 && breakdown[0].base.value == 20 && breakdown[0].tax.value == 1 && breakdown[1].tax.value == 3
}

test "exempt customers pay no tax" {
    let breakdown = tax_breakdown(standard_table(), "NY", true, [(TaxCategory.standard, Cents(10_000))])
    breakdown[0].tax.value == 0 && breakdown[0].rate.value == 0
}

test "an invoice totals its lines, discount and tax" {
    let built = invoice(1, customer("acme", "CA", 1_000_000), [line("WID", 2), line("BOOK", 1)], 10)
    built.value.subtotal.value == 6_999 && built.value.tax.value == 423 && built.value.total.value == 7_422 && built.value.due_day == 40
}

test "an unknown product stops the invoice" {
    try build_invoice(1, customer("acme", "CA", 0), catalog(), policy(), standard_table(), [line("NOPE", 1)], [], 1) recover {
        made: Invoice => false
        pricing(error) => error == PricingError.unknown_product("NOPE")
        InvoiceError => false
    }
}

test "an empty order is refused" try build_invoice(1, customer("acme", "CA", 0), catalog(), policy(), standard_table(), [], [], 1) recover { made: Invoice => false, empty_order() => true, InvoiceError => false }

test "nothing leaves a paid invoice" !can_transition(Status.paid, Status.void) && can_transition(Status.draft, Status.issued) && !can_transition(Status.issued, Status.draft)

test "a part payment leaves the invoice part paid" {
    let paid = try apply_payment(invoice(1, customer("acme", "CA", 0), [line("BOOK", 1)], 1), Cents(1_000))
    paid.value.status == Status.partially_paid && balance_due(paid) == 1_059
}

test "paying more than the balance is refused" try apply_payment(invoice(1, customer("acme", "CA", 0), [line("BOOK", 1)], 1), Cents(3_000)) recover { made: Invoice => false, over_balance(_, left) => left == 2_059, InvoiceError => false }

test "a credit note gives back its share of tax" {
    let credited = try credit_invoice(invoice(1, customer("acme", "CA", 0), [line("BOOK", 1)], 1), Cents(1_030), 5, "damaged")
    credited.1.tax_part.value == 30 && balance_due(credited.0) == 1_029
}

test "payments go to the oldest invoice first" {
    let buyer = customer("acme", "CA", 0)
    var invoices = [2: invoice(2, buyer, [line("BOOK", 1)], 20), 1: invoice(1, buyer, [line("BOOK", 1)], 10)]
    let outcome = allocate_payment(invoices, "acme", Cents(3_000), Strategy.oldest_first)
    outcome.allocations[0].invoice == 1 && outcome.allocations[1].amount.value == 941 && outcome.unapplied.value == 0
}

test "an exact match is paid before older invoices" {
    let buyer = customer("acme", "CA", 0)
    var invoices = [1: invoice(1, buyer, [line("WID", 1)], 10), 2: invoice(2, buyer, [line("BOOK", 1)], 20)]
    let outcome = allocate_payment(invoices, "acme", Cents(2_059), Strategy.exact_then_oldest)
    length(outcome.allocations) == 1 && outcome.allocations[0].invoice == 2
}

test "overpayment is left unapplied" {
    var invoices = [1: invoice(1, customer("acme", "CA", 0), [line("BOOK", 1)], 10)]
    allocate_payment(invoices, "acme", Cents(5_000), Strategy.oldest_first).unapplied.value == 2_941
}

test "a refund cannot exceed the credit" {
    var credits = ["acme": Cents(500)]
    try refund(credits, "acme", Cents(600)) recover { left: Cents => false, insufficient_credit(_, available, _) => available == 500 && credits["acme"].value == 500, PaymentError => false }
}

test "invoice postings balance" {
    let postings = invoice_postings(invoice(1, customer("acme", "NY", 0), [line("WID", 3)], 1))
    sum posting in postings { posting.value.debit.value } == sum posting in postings { posting.value.credit.value } && length(postings) == 3
}

test "aging buckets have inclusive upper bounds" bucket_for(0) == Bucket.current && bucket_for(30) == Bucket.days_1_30 && bucket_for(31) == Bucket.days_31_60 && bucket_for(91) == Bucket.over_90

test "reminders escalate one level at a time" next_level(Level.none, 80) == Level.friendly && next_level(Level.firm, 80) == Level.final_notice && next_level(Level.firm, 0) == Level.none

test "invoice numbers are padded" format_number(42) == "INV-000042"

test "commands are parsed in order" {
    let commands = try parse_commands(["trial", "dun", "30", "aging", "31"])
    length(commands) == 3
}

test "a missing end is reported" try parse_commands(["invoice", "acme", "3", "WID", "1"]) recover { found: List<Command> => false, unterminated(position) => position == 1, ParseError => false }

test "a script runs end to end" {
    let out = try run_script(["customer", "acme", "CA", "100000", "30", "taxable", "product", "WID", "standard", "2500", "invoice", "acme", "1", "WID", "2", "end", "pay", "acme", "6000", "5"])
    out[2] == "issued INV-000001 to acme total 53.63 due day 31" && out[3] == "payment 60.00 from acme applied to INV-000001 53.63, credit 6.37"
}

function promo(code: Text, rate: Int64, stackable: Bool) -> Promo effects { pure } {
    return Promo(PromoRecord { code = code, kind = PromoKind.percent_off(BasisPoints(rate)), min_subtotal = Cents(0), first_day = 1, last_day = 30, stackable = stackable })
}

function script(words: List<Text>) -> List<Text> effects { pure } {
    let setup = ["customer", "acme", "CA", "100000", "30", "taxable", "product", "WID", "standard", "2500", "invoice", "acme", "1", "WID", "4", "end"]
    return try run_script(setup + words) recover { out: List<Text> => out, ParseError => [] }
}

test "promotions stack on what is left" {
    let discount = try order_discount(policy(), Cents(10_000), [promo("A", 500, true), promo("B", 500, true)], 5)
    discount.value.promo.value == 975 && !discount.value.capped
}

test "the cap takes from the promotions" {
    let discount = try order_discount(policy(), Cents(200_000), [promo("A", 2_000, false)], 5)
    discount.value.volume.value == 4_000 && discount.value.promo.value == 16_000 && discount.value.capped
}

test "a solo promotion cannot be combined" try order_discount(policy(), Cents(10_000), [promo("A", 500, true), promo("B", 500, false)], 5) recover { found: Discount => false, promo_not_stackable(code) => code == "B", PricingError => false }

test "a promotion outside its days is refused" try order_discount(policy(), Cents(10_000), [promo("A", 500, true)], 31) recover { found: Discount => false, promo_expired(_, day) => day == 31, PricingError => false }

test "the first late fee is the minimum, within the cap" {
    let out = script(["dun", "40"])
    out[3] == "remind acme INV-000001 friendly 9 days, balance 107.25, fee 5.00"
}

test "no fee within the grace period" script(["dun", "36"])[3] == "remind acme INV-000001 friendly 5 days, balance 107.25"

test "a customer on hold gets no invoice" {
    let out = script(["hold", "acme", "invoice", "acme", "2", "WID", "1", "end"])
    out[4] == "rejected invoice for acme: customer acme is on hold"
}

test "an invoice over the credit limit is refused" script(["invoice", "acme", "2", "WID", "40", "end"])[3] == "rejected invoice for acme: customer acme would owe 1,158.30 over a limit of 1,000.00"

test "credit from an overpayment pays the next invoice" {
    let out = script(["pay", "acme", "20000", "3", "invoice", "acme", "4", "WID", "1", "end"])
    out[3] == "payment 200.00 from acme applied to INV-000001 107.25, credit 92.75" && out[4] == "issued INV-000002 to acme total 26.81 due day 34, credit applied 26.81"
}

test "the trial balance balances after a refund" {
    let out = script(["pay", "acme", "20000", "3", "refund", "acme", "2775", "4", "trial"])
    out[length(out) - 1] == "total                 172.25      172.25"
}

test "a voided invoice is reversed in the ledger" {
    let out = script(["void", "1", "trial"])
    out[3] == "voided INV-000001" && length(out) == 5
}

test "a statement lists invoices and the amount due" {
    let out = script(["statement", "acme", "45"])
    out[length(out) - 1] == "amount due 107.25" && out[7] == "aging current 0.00 | 1-30 107.25 | 31-60 0.00 | 61-90 0.00 | 90+ 0.00"
}
