module billing.change_tests

use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.new_customer
use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.balance_due
use billing.invoices.build_invoice
use billing.invoices.fee_invoice
use billing.invoices.transition
use billing.money.BasisPoints
use billing.money.Cents
use billing.payments.Allocation
use billing.payments.Strategy
use billing.payments.allocate_payment
use billing.payments.apply_credit
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
use billing.pricing.Product
use billing.pricing.Quantity
use billing.pricing.TaxCategory
use billing.pricing.simple_product
use billing.tax.standard_table

function acme() -> Customer
effects { pure }
{
    return try new_customer("acme", "acme", "CA", Cents(10_000_000), 30, false) recover {
        made: Customer => made
        CustomerError => {
            unreachable
        }
    }
}

/// An issued invoice for one BOOK (total 20.59 in CA), due issue day + 30.
function book(number: Int64, day: Int64) -> Invoice
effects { pure }
requires { number > 0 && day >= 0 && day <= 1_000 }
{
    let catalog = ["BOOK": simple_product("BOOK", "book", TaxCategory.reduced, Cents(1_999))]
    let policy = DiscountPolicy(PolicyRecord { tiers = [], cap = BasisPoints(10_000) })
    let draft = try build_invoice(number, acme(), catalog, policy, standard_table(), [OrderLine { sku = "BOOK", quantity = Quantity(1) }], [], day) recover {
        made: Invoice => made
        InvoiceError => {
            unreachable
        }
    }
    return try transition(draft, Status.issued) recover {
        made: Invoice => made
        InvoiceError => {
            unreachable
        }
    }
}

/// A goods invoice due day 40 and a late fee of 5.00 due day 20.
function mixed() -> Map<Int64, Invoice>
effects { pure }
{
    return [1: book(1, 10), 2: fee_invoice(2, "acme", 20, 9, Cents(500))]
}

test "goods are paid before an older late fee" {
    var invoices = mixed()
    let outcome = allocate_payment(invoices, "acme", Cents(2_059), Strategy.oldest_first)
    outcome.allocations == [Allocation { invoice = 1, amount = Cents(2_059) }] && outcome.unapplied.value == 0 && balance_due(invoices[2]) == 500 && invoices[1].value.status == Status.paid
}

test "what goods leave goes to late fees" {
    var invoices = mixed()
    let outcome = allocate_payment(invoices, "acme", Cents(2_300), Strategy.oldest_first)
    outcome.allocations == [Allocation { invoice = 1, amount = Cents(2_059) }, Allocation { invoice = 2, amount = Cents(241) }] && outcome.unapplied.value == 0
}

test "a payment over everything leaves the rest unapplied" {
    var invoices = mixed()
    let outcome = allocate_payment(invoices, "acme", Cents(3_000), Strategy.exact_then_oldest)
    length(outcome.allocations) == 2 && outcome.allocations[1].invoice == 2 && outcome.unapplied.value == 441
}

test "a payment that matches a late fee exactly still pays that fee" {
    var invoices = mixed()
    let outcome = allocate_payment(invoices, "acme", Cents(500), Strategy.exact_then_oldest)
    outcome.allocations == [Allocation { invoice = 2, amount = Cents(500) }] && balance_due(invoices[1]) == 2_059
}

test "a payment used up by the first of several invoices stops there" {
    var invoices = [1: book(1, 10), 2: book(2, 12), 3: book(3, 14)]
    let outcome = allocate_payment(invoices, "acme", Cents(2_059), Strategy.oldest_first)
    outcome.allocations == [Allocation { invoice = 1, amount = Cents(2_059) }] && balance_due(invoices[2]) == 2_059 && balance_due(invoices[3]) == 2_059
}

test "credit is used on goods before late fees" {
    var invoices = mixed()
    var credits = ["acme": Cents(600)]
    let outcome = apply_credit(invoices, credits, "acme")
    outcome.allocations == [Allocation { invoice = 1, amount = Cents(600) }] && length(credits) == 0 && balance_due(invoices[2]) == 500
}

test "without late fees payments still go oldest first" {
    var invoices = [2: book(2, 20), 1: book(1, 10)]
    let outcome = allocate_payment(invoices, "acme", Cents(3_000), Strategy.oldest_first)
    outcome.allocations == [Allocation { invoice = 1, amount = Cents(2_059) }, Allocation { invoice = 2, amount = Cents(941) }]
}
