module allocation.maintenance_tests

use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.stock.Order
use allocation.stock.OrderLine
use allocation.stock.by_priority

function task_order(id: Text, priority: Int64, units: Int64) -> Order
effects { pure }
{
    return Order { id = id, priority = priority, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = units }] }
}

function ids(orders: List<Order>) -> List<Text>
effects { pure }
{
    var found: List<Text> = []
    for order in orders {
        found += [order.id]
    }
    return found
}

test "task: among equal priorities the smaller order comes first" {
    ids(by_priority([task_order("big", 5, 9), task_order("small", 5, 2)])) == ["small", "big"]
}

test "task: the total over all lines decides" {
    let split = Order { id = "split", priority = 3, all_or_nothing = false, lines = [OrderLine { sku = "w", quantity = 2 }, OrderLine { sku = "g", quantity = 2 }] }
    ids(by_priority([split, task_order("one", 3, 3)])) == ["one", "split"]
}

test "task: priority still comes first" {
    ids(by_priority([task_order("small", 1, 1), task_order("big", 9, 50), task_order("mid", 5, 5)])) == ["big", "mid", "small"]
}

test "task: equal priority and size keep input order" {
    ids(by_priority([task_order("p", 4, 3), task_order("q", 4, 3), task_order("r", 4, 1), task_order("s", 4, 3)])) == ["r", "p", "q", "s"]
}

test "task: allocate serves the smaller order first" {
    var stock = ["w": 5]
    let results = try allocate([task_order("big", 2, 4), task_order("small", 2, 3)], stock)
    results[0].id == "small" && results[0].lines[0].allocated == 3 && results[1].id == "big" && results[1].lines[0].allocated == 2
}

test "task: mixed priorities and sizes" {
    let orders = [task_order("a", 1, 2), task_order("b", 2, 7), task_order("c", 1, 1), task_order("d", 2, 7), task_order("e", 2, 3)]
    ids(by_priority(orders)) == ["e", "b", "d", "c", "a"]
}
