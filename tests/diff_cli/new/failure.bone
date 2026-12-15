module diffs.failure

public enum StockError {
    unknown(sku: Int64),
    short(missing: Int64),
    closed,
}

/// A guard is added: the function fails in more cases.
public function guard_added(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.unknown(sku) when sku < 100
    StockError.short(count - sku) when count > sku
}
{
    return count
}

/// The last guard is removed: the function fails in fewer cases.
public function guard_removed(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.unknown(sku) when sku < 100
}
{
    return count
}

/// A guard's condition changes.
public function guard_changed(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.unknown(sku) when sku <= 100
}
{
    return count
}

/// The same guards in another order: where both hold, the other error wins.
public function guards_reordered(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.short(count - sku) when count > sku
    StockError.unknown(sku) when sku < 100
}
{
    return count
}

/// A guard is removed from before one that stays, which now takes its cases.
public function guard_exposed(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.short(count / sku) when count / sku > 10
}
{
    return count
}

/// The body may fail with one more error.
public function pattern_added(sku: Int64, count: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.unknown(sku) when sku < 100
    closed
}
{
    if count == 0 { fail StockError.closed }
    return count
}

/// Unchanged.
public function same(sku: Int64) -> Int64
effects { fails<StockError> }
fails {
    StockError.unknown(sku) when sku < 100
    closed
}
{
    if sku == 500 { fail StockError.closed }
    return sku
}
