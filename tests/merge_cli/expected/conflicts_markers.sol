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

<<<<<<< ours
=======
function unused_helper(value: Int64) -> Int64 effects { pure } {
    return value + 1
}
>>>>>>> theirs

// ---- discounts ----

<<<<<<< ours
@stable("shop.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 }
ensures { result >= 0 }
{
    return amount / 10
}
=======
@stable("shop.discount.v1")
public function discount(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0, amount < 1000000 }
{
    return amount / 10
}
>>>>>>> theirs

<<<<<<< ours
function helper(value: Int64) -> Int64 effects { pure } {
    return value
}
=======
function helper(value: Int64, extra: Int64) -> Int64 effects { pure } {
    return value + extra
}
>>>>>>> theirs
