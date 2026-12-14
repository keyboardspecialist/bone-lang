module programs.failure_guard_body_patterns

enum StockError {
    out_of_stock(missing: Int64),
    discontinued,
    recalled,
}

record Unavailable {
    sku: Int64,
}

// A guard, and a pattern line for the one error the body may raise.
function reserve(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.discontinued when sku < 0
    out_of_stock(_)
}
{
    if count > 10 { fail StockError.out_of_stock(count - 10) }
    if count == 0 { fail StockError.recalled }
    if sku == 999 { fail StockError.discontinued }
    return count
}

// The same, with a pattern line that also lets the body raise the guarded error.
function reserve_listed(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.discontinued when sku < 0
    out_of_stock(_)
    discontinued
}
{
    if count > 10 { fail StockError.out_of_stock(count - 10) }
    if sku == 999 { fail StockError.discontinued }
    return count
}

// Unavailable is only raised by the guard and needs no pattern line; StockError only by the body.
function ship(sku: Int64, count: Int64) -> Int64
effects { fails<Unavailable>, fails<StockError> }
fails {
    Unavailable { sku = sku } when sku == 0
    StockError
}
{
    if count > 10 { fail StockError.out_of_stock(count - 10) }
    if count == 7 { fail Unavailable { sku = sku } }
    return count
}

// Only guard lines: the body may not fail at all.
function guarded_only(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails { StockError.discontinued when sku < 0 }
{
    if count > 10 { fail StockError.out_of_stock(count - 10) }
    return count
}

// The body fails through a propagating try: allowed for out_of_stock, a violation for discontinued.
function reserve_again(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.recalled when sku == 13
    out_of_stock(_)
}
{
    return try reserve_listed(sku, count)
}

function stock_code(error: StockError) -> Int64 effects { pure } {
    return match error {
        out_of_stock(missing) => 0 - missing
        discontinued => 0 - 1000
        recalled => 0 - 2000
    }
}

function reserve_code(sku: Int64, count: Int64) -> Int64 effects { pure } {
    return try reserve(sku, count) recover { error: StockError => stock_code(error) }
}

function reserve_listed_code(sku: Int64, count: Int64) -> Int64 effects { pure } {
    return try reserve_listed(sku, count) recover { error: StockError => stock_code(error) }
}

function ship_code(sku: Int64, count: Int64) -> Int64 effects { pure } {
    return try ship(sku, count) recover {
        error: StockError => stock_code(error)
        Unavailable { sku } => 0 - 3000 - sku
    }
}

function reserve_again_code(sku: Int64, count: Int64) -> Int64 effects { pure } {
    return try reserve_again(sku, count) recover { error: StockError => stock_code(error) }
}

function guarded_only_code(sku: Int64, count: Int64) -> Int64 effects { pure } {
    return try guarded_only(sku, count) recover { error: StockError => stock_code(error) }
}

// out_of_stock(n): -n; discontinued: -1000; recalled: -2000; Unavailable { sku }: -3000 - sku
// rule 1: reserve(5, count); 2: reserve(-1, count); 3: reserve(999, count)
// rule 4: reserve_listed(999, count); 5: reserve_listed(-1, count)
// rule 6: ship(5, count); 7: ship(0, count)
// rule 8: guarded_only(5, count); 9: guarded_only(-1, count)
// rule 10: reserve_again(13, count); 11: reserve_again(999, count)
/// The value main prints.
public function launch(rule: Int64, count: Int64) -> Int64 effects { pure } {
    if rule == 1 { return reserve_code(5, count) }
    if rule == 2 { return reserve_code(0 - 1, count) }
    if rule == 3 { return reserve_code(999, count) }
    if rule == 4 { return reserve_listed_code(999, count) }
    if rule == 5 { return reserve_listed_code(0 - 1, count) }
    if rule == 6 { return ship_code(5, count) }
    if rule == 7 { return ship_code(0, count) }
    if rule == 8 { return guarded_only_code(5, count) }
    if rule == 9 { return guarded_only_code(0 - 1, count) }
    if rule == 10 { return reserve_again_code(13, count) }
    return reserve_again_code(999, count)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, count: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, count)) + "\n")
    return 0
}
