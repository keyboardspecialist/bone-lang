module shop.extra

use shop.catalog.Item

public function bulk_price(item: Item) -> Int64 effects { pure } {
    return item.price * item.quantity
}
