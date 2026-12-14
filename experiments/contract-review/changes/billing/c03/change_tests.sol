module billing.change_tests

use billing.customers.Customer
use billing.customers.CustomerError
use billing.customers.add_customer
use billing.customers.new_customer
use billing.customers.set_credit_limit
use billing.customers.set_terms
use billing.money.Cents

function made(id: Text, region: Text, limit: Int64, terms: Int64) -> Customer
effects { pure }
{
    return try new_customer(id, id, region, Cents(limit), terms, false) recover {
        customer: Customer => customer
        CustomerError => {
            unreachable
        }
    }
}

function directory() -> Map<Text, Customer>
effects { pure }
{
    var customers: Map<Text, Customer> = [:]
    try add_customer(customers, made("acme", "CA", 50_000, 30)) recover {
        () => {}
        CustomerError => {
            unreachable
        }
    }
    try add_customer(customers, made("zed", "OR", 0, 0)) recover {
        () => {}
        CustomerError => {
            unreachable
        }
    }
    return customers
}

test "new customers still take terms from 0 to 120 days only" {
    let low = try new_customer("a", "a", "CA", Cents(0), 0, false) recover { made: Customer => made.value.terms_days == 0, CustomerError => false }
    let high = try new_customer("a", "a", "CA", Cents(0), 120, false) recover { made: Customer => made.value.terms_days == 120, CustomerError => false }
    let below = try new_customer("a", "a", "CA", Cents(0), -1, false) recover { made: Customer => false, bad_terms(days) => days == -1, CustomerError => false }
    let above = try new_customer("a", "a", "CA", Cents(0), 121, false) recover { made: Customer => false, bad_terms(days) => days == 121, CustomerError => false }
    low && high && below && above
}

test "set_terms changes only the terms of that customer" {
    var customers = directory()
    try set_terms(customers, "acme", 45) recover {
        () => {}
        CustomerError => {
            unreachable
        }
    }
    customers["acme"].value.terms_days == 45 && customers["acme"].value.credit_limit.value == 50_000 && customers["acme"].value.region == "CA" && customers["zed"].value.terms_days == 0 && keys(customers) == ["acme", "zed"]
}

test "set_terms refuses terms out of range and unknown customers" {
    var customers = directory()
    let long = try set_terms(customers, "acme", 121) recover { () => false, bad_terms(days) => days == 121, CustomerError => false }
    let negative = try set_terms(customers, "zed", -3) recover { () => false, bad_terms(days) => days == -3, CustomerError => false }
    let unknown = try set_terms(customers, "bob", 10) recover { () => false, unknown(id) => id == "bob", CustomerError => false }
    let unknown_first = try set_terms(customers, "bob", 500) recover { () => false, unknown(id) => id == "bob", CustomerError => false }
    long && negative && unknown && unknown_first && customers["acme"].value.terms_days == 30 && customers["zed"].value.terms_days == 0
}

test "set_credit_limit changes only the limit" {
    var customers = directory()
    try set_credit_limit(customers, "zed", Cents(7_500)) recover {
        () => {}
        CustomerError => {
            unreachable
        }
    }
    let unknown = try set_credit_limit(customers, "bob", Cents(1)) recover { () => false, unknown(id) => id == "bob", CustomerError => false }
    unknown && customers["zed"].value.credit_limit.value == 7_500 && customers["zed"].value.terms_days == 0 && customers["acme"].value.credit_limit.value == 50_000
}
