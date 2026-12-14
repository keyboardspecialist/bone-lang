module allocation.probe_q2

use allocation.plan.allocate
use allocation.stock.Order
use allocation.stock.OrderLine
use allocation.stock.total_units

function probe_orders() -> List<Order>
effects { pure }
{
    return [
        Order { id = "a", priority = 1, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 3 }] },
        Order { id = "b", priority = 1, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 4 }, OrderLine { sku = "g", quantity = 1 }] },
    ]
}

// Stock: 5 w and 2 g, 7 units. Requested: 8 units. Allocated: 5 w and 1 g, 6 units.
function probe_totals() -> (Int64, Int64, Int64, Int64)
effects { pure }
{
    var stock = ["w": 5, "g": 2]
    let before = total_units(stock)
    let results = try allocate(probe_orders(), stock) recover {
        _ => []
    }
    let allocated = sum outcome in results { sum line in outcome.lines { line.allocated } }
    let requested = sum outcome in results { sum line in outcome.lines { line.requested } }
    return (before, total_units(stock), allocated, requested)
}

test "option A" {
    let totals = probe_totals()
    totals.1 == totals.0
}

test "option B" {
    let totals = probe_totals()
    totals.1 == totals.0 - totals.2 && totals.2 > 0
}

test "option C" {
    let totals = probe_totals()
    totals.1 == totals.0 - totals.3
}

test "option D" {
    let totals = probe_totals()
    totals.1 > totals.0
}
