module billing.payments

use billing.invoices.Invoice
use billing.invoices.InvoiceError
use billing.invoices.apply_payment
use billing.invoices.balance_due
use billing.invoices.exposure
use billing.invoices.format_number
use billing.invoices.open_invoices
use billing.money.Cents
use billing.money.format_cents
use billing.money.max_cents
use billing.money.min_of

/// Part of a payment applied to one invoice.
public record Allocation {
    invoice: Int64,
    amount: Cents,
}

/// How a payment was applied: to invoices, and what was left over.
public record PaymentOutcome {
    allocations: List<Allocation>,
    unapplied: Cents,
}

/// A payment received, as kept for statements.
public record Payment {
    customer: Text,
    day: Int64,
    amount: Cents,
    applied: Cents,
}

/// How to choose the invoices a payment goes to.
public enum Strategy {
    /// The invoice that fell due first is paid first.
    oldest_first,
    /// An open invoice whose balance is exactly the payment is paid alone;
    /// otherwise oldest first.
    exact_then_oldest,
}

/// Why a payment or refund was refused.
public enum PaymentError {
    zero_amount,
    insufficient_credit(customer: Text, available: Int64, requested: Int64),
}

/// What the allocations of outcome add up to.
public function applied_total(outcome: PaymentOutcome) -> Cents
effects { pure }
requires { sum allocation in outcome.allocations { allocation.amount.value } <= max_cents() }
ensures { result.value == sum allocation in outcome.allocations { allocation.amount.value } }
{
    var total = 0
    for allocation in outcome.allocations {
        total += allocation.amount.value
    }
    return Cents(total)
}

/// The number of customer's oldest open invoice whose balance is exactly
/// amount, if there is one.
public function exact_match(invoices: Map<Int64, Invoice>, customer: Text, amount: Cents) -> Option<Int64>
effects { pure }
requires { all (number, invoice) in invoices { invoice.value.number == number } }
ensures {
    match result {
        some(number) => balance_due(invoices[number]) == amount.value && invoices[number].value.customer == customer
        none => true
    }
}
{
    for invoice in open_invoices(invoices, customer) {
        if balance_due(invoice) == amount.value {
            return Option.some(invoice.value.number)
        }
    }
    return Option.none
}

/// Applies amount from customer to their open invoices as strategy says,
/// each invoice getting as much as it still owes until the amount runs
/// out. What no invoice needs is returned as unapplied.
public function allocate_payment(invoices: inout Map<Int64, Invoice>, customer: Text, amount: Cents, strategy: Strategy) -> PaymentOutcome
effects { pure }
requires {
    amount.value > 0
    all (number, invoice) in invoices { invoice.value.number == number }
}
ensures {
    sum allocation in result.allocations { allocation.amount.value } + result.unapplied.value == amount.value
    all allocation in result.allocations { allocation.amount.value > 0 }
    exposure(invoices, customer) == exposure(old(invoices), customer) - (amount.value - result.unapplied.value)
    result.unapplied.value == 0 || exposure(invoices, customer) == 0
    keys(invoices) == keys(old(invoices))
}
{
    var targets = open_invoices(invoices, customer)
    if strategy == Strategy.exact_then_oldest {
        match exact_match(invoices, customer, amount) {
            some(number) => { targets = [invoices[number]] }
            none => {}
        }
    }
    var left = amount.value
    var allocations: List<Allocation> = []
    for target in targets {
        if left > 0 {
            let share = min_of(left, balance_due(target))
            let paid = try apply_payment(target, Cents(share)) recover {
                updated: Invoice => updated
                InvoiceError => {
                    unreachable
                }
            }
            invoices[target.value.number] = paid
            allocations += [Allocation { invoice = target.value.number, amount = Cents(share) }]
            left -= share
        }
    }
    return PaymentOutcome { allocations = allocations, unapplied = Cents(left) }
}

/// The credit customer holds from earlier overpayments.
public function credit_of(credits: Map<Text, Cents>, customer: Text) -> Cents
effects { pure }
{
    return match get(credits, customer) {
        some(credit) => credit
        none => Cents(0)
    }
}

/// Adds amount to the credit customer holds.
public function add_credit(credits: inout Map<Text, Cents>, customer: Text, amount: Cents) -> ()
effects { pure }
requires { credit_of(credits, customer).value + amount.value <= max_cents() }
ensures { credit_of(credits, customer).value == credit_of(old(credits), customer).value + amount.value }
{
    if amount.value > 0 {
        credits[customer] = Cents(credit_of(credits, customer).value + amount.value)
    }
}

/// Applies the credit customer holds to their open invoices, oldest first.
/// What no invoice needs stays as credit.
public function apply_credit(invoices: inout Map<Int64, Invoice>, credits: inout Map<Text, Cents>, customer: Text) -> PaymentOutcome
effects { pure }
requires { all (number, invoice) in invoices { invoice.value.number == number } }
ensures {
    credit_of(credits, customer) == result.unapplied
    credit_of(old(credits), customer).value == applied_total(result).value + result.unapplied.value
}
{
    let credit = credit_of(credits, customer)
    if credit.value == 0 {
        return PaymentOutcome { allocations = [], unapplied = Cents(0) }
    }
    let outcome = allocate_payment(invoices, customer, credit, Strategy.oldest_first)
    if outcome.unapplied.value == 0 {
        credits = remove(credits, customer)
    } else {
        credits[customer] = outcome.unapplied
    }
    return outcome
}

/// Pays amount of customer's credit back to them. Returns the credit left.
public function refund(credits: inout Map<Text, Cents>, customer: Text, amount: Cents) -> Cents
effects { fails<PaymentError> }
ensures {
    result.value == credit_of(old(credits), customer).value - amount.value
    credit_of(credits, customer) == result
}
fails {
    PaymentError.zero_amount when amount.value == 0
    PaymentError.insufficient_credit(customer, credit_of(credits, customer).value, amount.value) when amount.value > credit_of(credits, customer).value
}
{
    let left = credit_of(credits, customer).value - amount.value
    if left == 0 {
        credits = remove(credits, customer)
    } else {
        credits[customer] = Cents(left)
    }
    return Cents(left)
}

/// The allocations of outcome as text: `INV-000001 100.00, INV-000003 5.00`,
/// or `none`.
public function describe(outcome: PaymentOutcome) -> Text
effects { pure }
{
    if length(outcome.allocations) == 0 {
        return "none"
    }
    var text = ""
    for allocation in outcome.allocations {
        if length(text) > 0 {
            text += ", "
        }
        text += format_number(allocation.invoice) + " " + format_cents(allocation.amount.value)
    }
    return text
}
