module dispatch.change_tests

use dispatch.geo.point
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Order
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.pricing.PricingError
use dispatch.pricing.Quote
use dispatch.pricing.customer_parcels
use dispatch.pricing.customer_quotes
use dispatch.pricing.quote
use dispatch.pricing.standard_tariff
use dispatch.time.window

function box(id: Text, order: Text) -> Parcel
effects { pure }
{
    return Parcel { id = id, order = order, weight = Grams(1000), volume = Liters(2), priority = Priority.standard, destination = point(150, 100), window = window(480, 900), fragile = false, signature = false }
}

function booking(id: Text, customer: Text, parcels: Int64) -> Order
effects { pure }
requires { parcels >= 0 && parcels <= 40 }
{
    var list: List<Parcel> = []
    for i in 0 .. parcels {
        list += [box(id + "-" + to_text(i), id)]
    }
    return Order { id = id, customer = customer, parcels = list }
}

test "parcels are counted per customer" {
    let orders = [booking("o1", "acme", 1), booking("o2", "bolt", 3), booking("o3", "acme", 4)]
    customer_parcels(orders, "acme") == 5 && customer_parcels(orders, "bolt") == 3 && customer_parcels(orders, "zeta") == 0
}

test "a customer's orders share the discount band of all their parcels" {
    let orders = [booking("o1", "acme", 1), booking("o2", "bolt", 1), booking("o3", "acme", 4)]
    let quotes = try customer_quotes(standard_tariff(), point(100, 100), orders)
    length(quotes) == 3 && quotes[0].value.order == "o1" && quotes[0].value.subtotal == 650 && quotes[0].value.discount == 65 && quotes[2].value.subtotal == 2600 && quotes[2].value.discount == 260 && quotes[1].value.discount == 0
}

test "an order alone for its customer is priced as quote prices it" {
    let orders = [booking("o1", "acme", 1), booking("o2", "bolt", 3), booking("o3", "cora", 12)]
    let quotes = try customer_quotes(standard_tariff(), point(100, 100), orders)
    var same = length(quotes) == 3
    for i in 0 .. length(orders) {
        let alone = try quote(standard_tariff(), point(100, 100), orders[i])
        same = same && quotes[i] == alone
    }
    same
}

test "quote still gives the discount of the order's own parcels" {
    let price = try quote(standard_tariff(), point(100, 100), booking("o1", "acme", 2))
    price.value.subtotal == 1300 && price.value.discount == 65 && price.value.total == 1335
}

test "an empty order among them cannot be priced" {
    try customer_quotes(standard_tariff(), point(100, 100), [booking("o1", "acme", 2), booking("o2", "acme", 0)]) recover {
        q: List<Quote> => false
        empty_order(id) => id == "o2"
        PricingError => false
    }
}
