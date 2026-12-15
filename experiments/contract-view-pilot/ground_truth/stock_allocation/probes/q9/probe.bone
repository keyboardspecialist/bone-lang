module allocation.probe_q9

use allocation.plan.OrderError
use allocation.plan.validate
use allocation.stock.Order
use allocation.stock.OrderLine

function probe_orders() -> List<Order>
effects { pure }
{
    return [
        Order { id = "a", priority = 1, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 0 }] },
        Order { id = "a", priority = 2, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 1 }] },
    ]
}

test "option A" {
    try validate(probe_orders()) recover {
        () => false
        duplicate_id(id) => id == "a"
        OrderError => false
    }
}

test "option B" {
    try validate(probe_orders()) recover {
        () => false
        bad_quantity(id, sku, quantity) => id == "a" && sku == "w" && quantity == 0
        OrderError => false
    }
}

test "option C" {
    try validate(probe_orders()) recover {
        () => false
        empty_order(_) => true
        OrderError => false
    }
}

test "option D" {
    try validate(probe_orders()) recover {
        () => true
        OrderError => false
    }
}
