// Imports merged as a set of names, grouped or not.
module shop.main

use shop.catalog.{
    Item,
    discount,
    stock,
}
use shop.tax.rate
use shop.tax.region

public function total() -> Int64 effects { pure } {
    return 1
}
