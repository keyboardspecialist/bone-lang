module shop.main

use shop.catalog.Item
use shop.catalog.price_of

public function total(item: Item) -> Int64 effects { pure } {
    return price_of(item, 1)
}

test "total matches the price" total(Item { price = 3, quantity = 1 }) == 3
