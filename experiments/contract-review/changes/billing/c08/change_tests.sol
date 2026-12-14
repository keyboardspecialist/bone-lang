module billing.change_tests

use billing.collections.Bucket
use billing.collections.DunningState
use billing.collections.FeePolicy
use billing.collections.FeeRecord
use billing.collections.Level
use billing.collections.bucket_for
use billing.collections.late_fee
use billing.collections.level_rank
use billing.collections.run_dunning
use billing.collections.target_level
use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.new_customer
use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.OrderLine
use billing.invoices.Status
use billing.invoices.apply_payment
use billing.invoices.build_invoice
use billing.invoices.fee_invoice
use billing.invoices.transition
use billing.money.BasisPoints
use billing.money.Cents
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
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

/// An issued invoice for quantity BOOKs (20.59 each in CA), due issue day + 30.
function books(number: Int64, quantity: Int64, day: Int64) -> Invoice
effects { pure }
requires { number > 0 && quantity > 0 && quantity <= 100 && day >= 0 && day <= 1_000 }
{
    let catalog = ["BOOK": simple_product("BOOK", "book", TaxCategory.reduced, Cents(1_999))]
    let policy = DiscountPolicy(PolicyRecord { tiers = [], cap = BasisPoints(10_000) })
    let draft = try build_invoice(number, acme(), catalog, policy, standard_table(), [OrderLine { sku = "BOOK", quantity = Quantity(quantity) }], [], day) recover {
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

function fees() -> FeePolicy
effects { pure }
{
    return FeePolicy(FeeRecord { grace_days = 5, rate = BasisPoints(150), minimum = Cents(500), cap = BasisPoints(1_000), interval_days = 30 })
}

test "every bucket boundary" {
    bucket_for(0) == Bucket.current && bucket_for(1) == Bucket.days_1_30 && bucket_for(30) == Bucket.days_1_30 && bucket_for(31) == Bucket.days_31_60 && bucket_for(60) == Bucket.days_31_60 && bucket_for(61) == Bucket.days_61_90 && bucket_for(90) == Bucket.days_61_90 && bucket_for(91) == Bucket.over_90 && bucket_for(5_000) == Bucket.over_90
}

test "every level threshold" {
    target_level(0) == Level.none && target_level(1) == Level.friendly && target_level(14) == Level.friendly && target_level(15) == Level.firm && target_level(44) == Level.firm && target_level(45) == Level.final_notice && target_level(74) == Level.final_notice && target_level(75) == Level.collections && target_level(1_000) == Level.collections
}

test "levels rank in escalation order" {
    level_rank(Level.none) == 0 && level_rank(Level.friendly) == 1 && level_rank(Level.firm) == 2 && level_rank(Level.final_notice) == 3 && level_rank(Level.collections) == 4
}

test "late fees: grace, interval, minimum, rate and cap" {
    let small = books(1, 1, 0)
    let large = books(2, 100, 0)
    let paid = try apply_payment(books(3, 1, 0), Cents(2_059))
    late_fee(small, fees(), Cents(0), Option.none, 35).value == 0 && late_fee(small, fees(), Cents(0), Option.none, 36).value == 205 && late_fee(paid, fees(), Cents(0), Option.none, 90).value == 0 && late_fee(large, fees(), Cents(0), Option.none, 40).value == 3_088 && late_fee(large, fees(), Cents(3_088), Option.some(40), 69).value == 0 && late_fee(large, fees(), Cents(3_088), Option.some(40), 70).value == 3_088 && late_fee(large, fees(), Cents(19_000), Option.some(70), 100).value == 1_589 && late_fee(large, fees(), Cents(20_589), Option.some(100), 130).value == 0
}

test "reminders equally overdue come lowest number first" {
    var state = DunningState { levels = [:], fees = [:], fee_days = [:] }
    let invoices = [7: books(7, 1, 0), 3: books(3, 1, 0), 5: books(5, 1, 5), 9: fee_invoice(9, "acme", 0, 3, Cents(500))]
    let reminders = run_dunning(invoices, state, fees(), 40)
    length(reminders) == 3 && reminders[0].invoice == 3 && reminders[1].invoice == 7 && reminders[2].invoice == 5 && reminders[0].days_overdue == 10 && reminders[2].days_overdue == 5 && reminders[2].fee.value == 0 && reminders[0].balance == 2_059 && state.levels[5] == Level.friendly && get(state.levels, 9) == Option.none
}
