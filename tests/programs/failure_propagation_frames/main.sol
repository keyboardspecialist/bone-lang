module programs.failure_propagation_frames

enum CatalogError {
    unknown_item(code: Int64),
}

enum StockError {
    out_of_stock(missing: Int64),
}

function stock_level(code: Int64) -> Int64 effects { fails<CatalogError> } {
    if code < 0 || code > 9 { fail CatalogError.unknown_item(code) }
    return 10 - code
}

function reserve(code: Int64, quantity: Int64) -> Int64 {
    let available = try stock_level(code)
    if quantity > available { fail StockError.out_of_stock(quantity - available) }
    return available - quantity
}

function reserve_pair(code: Int64, quantity: Int64) -> Int64 {
    let first = try reserve(code, quantity)
    let second = try reserve(code + 1, quantity)
    return first * 100 + second
}

function order(code: Int64, quantity: Int64) -> Int64 {
    return try reserve_pair(code, quantity) recover {
        out_of_stock(missing) => 0 - missing
    }
}

/// The value main prints.
public function launch(code: Int64, quantity: Int64) -> Int64
effects { fails<CatalogError> } {
    return try order(code, quantity)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, code: Int64, quantity: Int64) -> Int64
effects { console.write<console>, fails<CatalogError> } {
    console.write(to_text(try launch(code, quantity)) + "\n")
    return 0
}
