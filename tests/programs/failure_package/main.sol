module programs.failure_package.main
use programs.failure_package.inventory.InventoryError
use programs.failure_package.inventory.take

function take_or_none(sku: Int64, quantity: Int64) -> Int64 {
    return try take(sku, quantity) recover {
        short(missing) => 0 - missing
        unknown(sku) => { fail InventoryError.unknown(sku) }
    }
}

/// The value main prints.
public function launch(sku: Int64, quantity: Int64) -> Int64
effects { fails<InventoryError> } {
    return try take_or_none(sku, quantity)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, sku: Int64, quantity: Int64) -> Int64
effects { console.write<console>, fails<InventoryError> } {
    console.write(to_text(try launch(sku, quantity)) + "\n")
    return 0
}
