// The catalog of the shop.
module shop.catalog

public record Item {
    price: Int64,
    quantity: Int64,
}

/// The price of one item, never more than its list price.
public function price_of(item: Item) -> Int64
effects { pure }
requires { item.price >= 0 }
ensures { result >= 0, result <= item.price }
{
    return item.price
}

function unused_helper(value: Int64) -> Int64 effects { pure } {
    return value
}

// ---- discounts ----

@stable("shop.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 }
{
    return amount / 10
}
