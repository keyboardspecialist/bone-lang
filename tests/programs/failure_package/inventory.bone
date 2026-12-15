module programs.failure_package.inventory

public enum InventoryError {
    unknown(sku: Int64),
    short(missing: Int64),
}

public function take(sku: Int64, quantity: Int64) -> Int64
effects { fails<InventoryError> }
requires { quantity > 0 }
fails {
    InventoryError.unknown(sku) when sku < 100
    InventoryError.short(quantity - sku % 100) when quantity > sku % 100
}
{
    let stock = sku % 100
    return stock - quantity
}
