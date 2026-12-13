module programs.failure_package.inventory

public enum InventoryError {
    unknown(sku: Int64),
    short(missing: Int64),
}

public function take(sku: Int64, quantity: Int64) -> Int64
effects { fails<InventoryError> }
requires { quantity > 0 }
fails {
    unknown(sku) when sku < 100
    short(missing) when sku >= 100 && quantity > sku % 100
}
{
    if sku < 100 { fail InventoryError.unknown(sku) }
    let stock = sku % 100
    if quantity > stock { fail InventoryError.short(quantity - stock) }
    return stock - quantity
}
