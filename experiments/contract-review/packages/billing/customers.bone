module billing.customers

use billing.money.Cents

/// What is known about a customer before it is checked.
public record CustomerRecord {
    id: Text,
    name: Text,
    /// The tax region the customer is billed in, such as `CA`.
    region: Text,
    /// The most the customer may owe at once. Zero means cash only.
    credit_limit: Cents,
    /// Days after the issue day an invoice falls due.
    terms_days: Int64,
    tax_exempt: Bool,
    /// A customer on hold gets no new invoices.
    on_hold: Bool,
}

/// A customer: an id, a region, and payment terms of at most 120 days.
public type Customer = refined CustomerRecord where length(self.id) > 0 && length(self.region) > 0 && self.terms_days >= 0 && self.terms_days <= 120

/// Why an operation on customers was refused.
public enum CustomerError {
    unknown(id: Text),
    duplicate(id: Text),
    bad_terms(days: Int64),
    on_hold(id: Text),
    over_limit(id: Text, exposure: Int64, limit: Int64),
}

/// A customer not on hold, with the given terms.
public function new_customer(id: Text, name: Text, region: Text, credit_limit: Cents, terms_days: Int64, tax_exempt: Bool) -> Customer
effects { fails<CustomerError> }
requires { length(id) > 0 && length(region) > 0 }
ensures {
    result.value.id == id && result.value.region == region
    result.value.credit_limit == credit_limit && result.value.terms_days == terms_days
    !result.value.on_hold
}
fails { CustomerError.bad_terms(terms_days) when terms_days < 0 || terms_days > 120 }
{
    return Customer(CustomerRecord {
            id = id,
            name = name,
            region = region,
            credit_limit = credit_limit,
            terms_days = terms_days,
            tax_exempt = tax_exempt,
            on_hold = false,
        })
}

/// Adds customer to directory under its id.
public function add_customer(directory: inout Map<Text, Customer>, customer: Customer) -> ()
effects { fails<CustomerError> }
ensures {
    length(directory) == length(old(directory)) + 1
    directory[customer.value.id] == customer
}
fails { CustomerError.duplicate(customer.value.id) when get(directory, customer.value.id) != Option.none }
{
    directory[customer.value.id] = customer
}

/// The customer with id.
public function find_customer(directory: Map<Text, Customer>, id: Text) -> Customer
effects { fails<CustomerError> }
ensures { result == directory[id] }
fails { CustomerError.unknown(id) when get(directory, id) == Option.none }
{
    return directory[id]
}

/// The day an invoice issued on issue_day falls due for customer.
public function due_day(customer: Customer, issue_day: Int64) -> Int64
effects { pure }
requires { issue_day >= 0 && issue_day <= 1_000_000 }
ensures { result == issue_day + customer.value.terms_days }
{
    return issue_day + customer.value.terms_days
}

/// Checks that customer may be invoiced amount more when they already owe
/// exposure. A customer on hold may not be invoiced at all; any other may
/// owe up to their credit limit, the limit itself included.
public function check_credit(customer: Customer, exposure: Int64, amount: Cents) -> ()
effects { fails<CustomerError> }
requires { exposure >= 0 && exposure <= 1_000_000_000_000 }
fails {
    CustomerError.on_hold(customer.value.id) when customer.value.on_hold
    CustomerError.over_limit(customer.value.id, exposure + amount.value, customer.value.credit_limit.value) when exposure + amount.value > customer.value.credit_limit.value
}
{
}

/// Puts the customer with id on hold, or takes them off it.
public function set_hold(directory: inout Map<Text, Customer>, id: Text, hold: Bool) -> ()
effects { fails<CustomerError> }
ensures {
    keys(directory) == keys(old(directory))
    directory[id].value.on_hold == hold
}
fails { CustomerError.unknown(id) when get(directory, id) == Option.none }
{
    var fields = directory[id].value
    fields.on_hold = hold
    directory[id] = Customer(fields)
}

/// ids with id inserted before the first id that sorts after it.
public function insert_sorted(ids: List<Text>, id: Text) -> List<Text>
effects { pure }
ensures {
    length(result) == length(ids) + 1
    any placed in result { placed == id }
}
{
    var placed: List<Text> = []
    var done = false
    for existing in ids {
        if !done && id < existing {
            placed += [id]
            done = true
        }
        placed += [existing]
    }
    if !done {
        placed += [id]
    }
    return placed
}
