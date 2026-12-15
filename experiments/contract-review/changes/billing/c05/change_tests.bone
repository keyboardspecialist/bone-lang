module billing.change_tests

use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.new_customer
use billing.invoices.CreditNote
use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.apply_payment
use billing.invoices.balance_due
use billing.invoices.build_invoice
use billing.invoices.credit_invoice
use billing.invoices.is_open
use billing.invoices.transition
use billing.money.BasisPoints
use billing.money.Cents
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
use billing.pricing.Quantity
use billing.pricing.TaxCategory
use billing.pricing.simple_product
use billing.tax.standard_table

/// An issued invoice for one book at 19.99 in CA: total 20.59, of which 0.60 is tax.
function book() -> Invoice
effects { pure }
{
    let buyer = try new_customer("acme", "Acme", "CA", Cents(0), 30, false) recover {
        made: Customer => made
        CustomerError => {
            unreachable
        }
    }
    let catalog = ["BOOK": simple_product("BOOK", "book", TaxCategory.reduced, Cents(1_999))]
    let policy = DiscountPolicy(PolicyRecord { tiers = [], cap = BasisPoints(0) })
    let draft = try build_invoice(1, buyer, catalog, policy, standard_table(), [OrderLine { sku = "BOOK", quantity = Quantity(1) }], [], 1) recover {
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

test "a credit note for the rest of a part-paid invoice settles it" {
    let part = try apply_payment(book(), Cents(1_000))
    let credited = try credit_invoice(part, Cents(1_059), 3, "returned")
    credited.0.value.status == Status.paid && balance_due(credited.0) == 0 && !is_open(credited.0) && credited.0.value.paid.value == 1_000 && credited.0.value.credited.value == 1_059
}

test "a payment for the rest of a credited invoice settles it" {
    let credited = try credit_invoice(book(), Cents(59), 2, "damaged")
    let paid = try apply_payment(credited.0, Cents(2_000))
    credited.0.value.status == Status.issued && paid.value.status == Status.paid && balance_due(paid) == 0
}

test "partial payments and credits keep their statuses" {
    let credited = try credit_invoice(book(), Cents(500), 2, "x")
    let part = try apply_payment(credited.0, Cents(500))
    let again = try credit_invoice(part, Cents(500), 3, "y")
    credited.0.value.status == Status.issued && part.value.status == Status.partially_paid && again.0.value.status == Status.partially_paid && balance_due(again.0) == 559
}

test "a credit note still gives back its share of tax" {
    let whole = try credit_invoice(book(), Cents(2_059), 4, "returned")
    let part = try credit_invoice(book(), Cents(1_030), 4, "half")
    whole.0.value.status == Status.paid && whole.1.tax_part.value == 60 && part.1.tax_part.value == 30 && part.1.invoice == 1
}
