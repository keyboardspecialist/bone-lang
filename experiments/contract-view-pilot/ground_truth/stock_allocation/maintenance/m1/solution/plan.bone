module allocation.plan

use allocation.stock.Order
use allocation.stock.by_priority
use allocation.stock.on_hand
use allocation.stock.take
use allocation.stock.total_units
use allocation.stock.valid_stock

/// Why a list of orders cannot be allocated.
public enum OrderError {
    duplicate_id(id: Text),
    negative_priority(id: Text, priority: Int64),
    empty_order(id: Text),
    bad_quantity(id: Text, sku: Text, quantity: Int64),
    repeated_sku(id: Text, sku: Text),
}

/// How much of an order was filled.
public enum Fill {
    complete,
    partial,
    unfilled,
}

/// What one order line asked for and what it received.
public record LineResult {
    sku: Text,
    requested: Int64,
    allocated: Int64,
}

/// The outcome for one order.
public record OrderResult {
    id: Text,
    fill: Fill,
    lines: List<LineResult>,
}

/// Checks that every order id is used once, no priority is negative, every
/// order has at least one line, every quantity is positive, and no order
/// names an item twice.
public function validate(orders: List<Order>) -> ()
effects { fails<OrderError> }
fails {
    duplicate_id(_)
    negative_priority(_, _)
    empty_order(_)
    bad_quantity(_, _, _)
    repeated_sku(_, _)
}
{
    var seen: List<Text> = []
    for order in orders {
        if any id in seen { id == order.id } {
            fail OrderError.duplicate_id(order.id)
        }
        seen += [order.id]
        if order.priority < 0 {
            fail OrderError.negative_priority(order.id, order.priority)
        }
        if length(order.lines) == 0 {
            fail OrderError.empty_order(order.id)
        }
        var skus: List<Text> = []
        for line in order.lines {
            if line.quantity <= 0 {
                fail OrderError.bad_quantity(order.id, line.sku, line.quantity)
            }
            if any sku in skus { sku == line.sku } {
                fail OrderError.repeated_sku(order.id, line.sku)
            }
            skus += [line.sku]
        }
    }
}

/// How completely a set of lines was filled.
public function fill_of(lines: List<LineResult>) -> Fill
effects { pure }
{
    let requested = sum line in lines { line.requested }
    let allocated = sum line in lines { line.allocated }
    if allocated == 0 {
        return Fill.unfilled
    }
    if allocated == requested {
        return Fill.complete
    }
    return Fill.partial
}

/// The units allocated to one order over all its lines.
public function allocated_units(outcome: OrderResult) -> Int64
effects { pure }
ensures { result == sum line in outcome.lines { line.allocated } }
{
    return sum line in outcome.lines { line.allocated }
}

/// Whether stock holds enough for every line of order in full.
function can_fill(order: Order, stock: Map<Text, Int64>) -> Bool
effects { pure }
{
    return all line in order.lines { on_hand(stock, line.sku) >= line.quantity }
}

/// Allocates stock to orders, highest priority first, and returns one result
/// per order in the order they were served. An all-or-nothing order takes
/// stock only when every one of its lines can be filled in full; any other
/// order takes what there is. What is not allocated stays in stock.
public function allocate(orders: List<Order>, stock: inout Map<Text, Int64>) -> List<OrderResult>
effects { fails<OrderError> }
requires { valid_stock(stock) }
ensures {
    length(result) == length(orders)
    valid_stock(stock)
    total_units(stock) == total_units(old(stock)) - sum outcome in result { allocated_units(outcome) }
    all outcome in result { all line in outcome.lines { line.allocated >= 0 && line.allocated <= line.requested } }
}
fails {
    duplicate_id(_)
    negative_priority(_, _)
    empty_order(_)
    bad_quantity(_, _, _)
    repeated_sku(_, _)
}
{
    try validate(orders)
    var results: List<OrderResult> = []
    for order in by_priority(orders) {
        var lines: List<LineResult> = []
        let ship = !order.all_or_nothing || can_fill(order, stock)
        for line in order.lines {
            var allocated = 0
            if ship {
                allocated = take(stock, line.sku, line.quantity)
            }
            lines += [LineResult { sku = line.sku, requested = line.quantity, allocated = allocated }]
        }
        results += [OrderResult { id = order.id, fill = fill_of(lines), lines = lines }]
    }
    return results
}

/// The units still missing for each item, in the order the items first fall
/// short.
public function backorders(results: List<OrderResult>) -> Map<Text, Int64>
effects { pure }
{
    var missing: Map<Text, Int64> = [:]
    for outcome in results {
        for line in outcome.lines {
            let short = line.requested - line.allocated
            if short > 0 {
                missing[line.sku] = on_hand(missing, line.sku) + short
            }
        }
    }
    return missing
}

/// The share of requested units that were allocated, as a whole percentage.
public function fill_rate(results: List<OrderResult>) -> Int64
effects { pure }
ensures { result >= 0 && result <= 100 }
{
    var requested = 0
    var allocated = 0
    for outcome in results {
        for line in outcome.lines {
            requested += line.requested
            allocated += line.allocated
        }
    }
    if requested == 0 {
        return 100
    }
    return allocated * 100 / requested
}
