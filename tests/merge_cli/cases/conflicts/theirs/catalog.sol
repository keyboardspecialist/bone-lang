// The catalog of the shop.
module shop.catalog

public record Item {
    price: Int64,
    quantity: Int64,
}

/// The price of one item.
public function price_of(item: Item) -> Int64
effects { pure }
requires { item.price >= 0 }
ensures { result >= 0 }
{
    return item.price
}

function unused_helper(value: Int64) -> Int64 effects { pure } {
    return value + 1
}

// ---- discounts ----

@stable("shop.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0, amount < 1000000 }
{
    return amount / 10
}

function helper(value: Int64, extra: Int64) -> Int64 effects { pure } {
    return value + extra
}
