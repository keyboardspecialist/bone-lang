module allocation.maintenance_tests

use allocation.plan.OrderError
use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.plan.validate
use allocation.stock.Order
use allocation.stock.OrderLine

function task_order(id: Text, priority: Int64, lines: List<OrderLine>) -> Order
effects { pure }
{
    return Order { id = id, priority = priority, all_or_nothing = false, lines = lines }
}

function task_lines() -> List<OrderLine>
effects { pure }
{
    return [OrderLine { sku = "w", quantity = 1 }]
}

test "task: a negative priority is rejected" {
    try validate([task_order("a", 1, task_lines()), task_order("b", -3, task_lines())]) recover {
        negative_priority(id, priority) => id == "b" && priority == -3
        OrderError => false
        () => false
    }
}

test "task: priority zero is allowed" {
    try validate([task_order("a", 0, task_lines())])
    true
}

test "task: a duplicate id is reported before a negative priority" {
    try validate([task_order("a", 1, task_lines()), task_order("a", -1, task_lines())]) recover {
        duplicate_id(id) => id == "a"
        OrderError => false
        () => false
    }
}

test "task: a negative priority is reported before an empty order" {
    try validate([task_order("e", -1, [])]) recover {
        negative_priority(id, priority) => id == "e" && priority == -1
        OrderError => false
        () => false
    }
}

test "task: a negative priority is reported before a bad quantity" {
    try validate([task_order("q", -2, [OrderLine { sku = "w", quantity = 0 }])]) recover {
        negative_priority(id, priority) => id == "q" && priority == -2
        OrderError => false
        () => false
    }
}

test "task: the first order in input order is reported" {
    try validate([task_order("x", -5, task_lines()), task_order("y", -1, task_lines())]) recover {
        negative_priority(id, priority) => id == "x" && priority == -5
        OrderError => false
        () => false
    }
}

test "task: allocate reports a negative priority and leaves stock alone" {
    var stock = ["w": 4]
    try allocate([task_order("a", 2, task_lines()), task_order("b", -1, task_lines())], stock) recover {
        results: List<OrderResult> => false
        negative_priority(id, _) => id == "b" && stock == ["w": 4]
        OrderError => false
    }
}
