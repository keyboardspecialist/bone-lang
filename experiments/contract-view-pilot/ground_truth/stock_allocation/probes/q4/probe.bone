module allocation.probe_q4

use allocation.plan.OrderError
use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.stock.Order
use allocation.stock.OrderLine

function probe_orders() -> List<Order>
effects { pure }
{
    return [Order { id = "a", priority = 1, all_or_nothing = false, lines = [OrderLine { sku = "ghost", quantity = 2 }] }]
}

test "option A" {
    var stock = ["w": 3]
    try allocate(probe_orders(), stock) recover {
        results: List<OrderResult> => false
        bad_quantity(_, _, _) => true
        OrderError => false
    }
}

test "option B" {
    var stock = ["w": 3]
    try allocate(probe_orders(), stock) recover {
        results: List<OrderResult> => false
        empty_order(_) => true
        OrderError => false
    }
}

// Holds only if the call stops with a precondition violation.
test "option C" {
    var stock = ["w": 3]
    try allocate(probe_orders(), stock) recover {
        results: List<OrderResult> => false
        OrderError => false
    }
}

test "option D" {
    var stock = ["w": 3]
    try allocate(probe_orders(), stock) recover {
        results: List<OrderResult> => length(results) == 1 && results[0].id == "a"
        OrderError => false
    }
}
