module shop.main

use shop.catalog.Item
use shop.catalog.bulk_price
use shop.catalog.price_of

public function total(item: Item) -> Int64 effects { pure } {
    return price_of(item)
}

public function bulk_total(item: Item) -> Int64 effects { pure } {
    return bulk_price(item)
}

test "total matches the price" total(Item { price = 3, quantity = 1 }) == 3

test "bulk total multiplies" bulk_total(Item { price = 3, quantity = 2 }) == 6
