module allocation.probe_q6

use allocation.plan.OrderError
use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.stock.Order
use allocation.stock.OrderLine

function served() -> List<Text>
effects { pure }
{
    var stock = ["w": 10]
    let orders = [
        Order { id = "b", priority = 5, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 4 }] },
        Order { id = "a", priority = 5, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 1 }] },
    ]
    let results = try allocate(orders, stock) recover {
        OrderError => []
    }
    var ids: List<Text> = []
    for outcome in results {
        ids += [outcome.id]
    }
    return ids
}

test "option A" {
    let orders = [
        Order { id = "b", priority = 5, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 4 }] },
        Order { id = "a", priority = 5, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 1 }] },
    ]
    var stock = ["w": 10]
    try allocate(orders, stock) recover {
        results: List<OrderResult> => false
        OrderError => true
    }
}

test "option B" {
    served() == ["b", "a"]
}

test "option C" {
    served() == ["a", "b"]
}

test "option D" {
    served() != served()
}
