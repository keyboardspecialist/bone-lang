module shop.catalog

public function bulk_price(item: Item) -> Int64 effects { pure } {
    return item.price * item.quantity
}

function first_extra() -> Int64 effects { pure } { return 1 }

function second_extra() -> Int64 effects { pure } { return 2 }
