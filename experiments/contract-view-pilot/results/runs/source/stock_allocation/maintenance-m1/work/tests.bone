module allocation.tests

use allocation.cli.InputError
use allocation.cli.Request
use allocation.cli.parse_request
use allocation.cli.render
use allocation.plan.Fill
use allocation.plan.LineResult
use allocation.plan.OrderError
use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.plan.backorders
use allocation.plan.fill_rate
use allocation.stock.Order
use allocation.stock.OrderLine
use allocation.stock.by_priority
use allocation.stock.take

function order(id: Text, priority: Int64, all_or_nothing: Bool, lines: List<OrderLine>) -> Order
effects { pure }
{
    return Order { id = id, priority = priority, all_or_nothing = all_or_nothing, lines = lines }
}

function line(sku: Text, quantity: Int64) -> OrderLine
effects { pure }
{
    return OrderLine { sku = sku, quantity = quantity }
}

test "take never takes more than is on hand" {
    var stock = ["widget": 5, "gadget": 2]
    let taken = take(stock, "widget", 8)
    taken == 5 && stock == ["widget": 0, "gadget": 2]
}

test "higher priority is served first" {
    let ordered = by_priority([order("a", 1, false, [line("w", 1)]), order("b", 9, false, [line("w", 1)])])
    ordered[0].id == "b" && ordered[1].id == "a"
}

test "an order takes what there is" {
    var stock = ["widget": 4]
    let results = try allocate([order("a", 1, false, [line("widget", 6)])], stock)
    results[0].fill == Fill.partial && results[0].lines[0].allocated == 4 && stock["widget"] == 0
}

test "an all-or-nothing order that cannot be filled takes nothing" {
    var stock = ["widget": 4, "gadget": 9]
    let results = try allocate([order("a", 1, true, [line("gadget", 2), line("widget", 6)])], stock)
    results[0].fill == Fill.unfilled && stock == ["widget": 4, "gadget": 9]
}

test "a repeated order id is rejected" {
    var stock = ["widget": 4]
    let orders = [order("a", 1, false, [line("widget", 1)]), order("a", 2, false, [line("widget", 1)])]
    try allocate(orders, stock) recover {
        results: List<OrderResult> => false
        duplicate_id(id) => id == "a"
        OrderError => false
    }
}

test "backorders add up the shortfall per item" {
    let results = [
        OrderResult { id = "a", fill = Fill.partial, lines = [LineResult { sku = "w", requested = 5, allocated = 2 }] },
        OrderResult { id = "b", fill = Fill.unfilled, lines = [LineResult { sku = "w", requested = 1, allocated = 0 }] },
    ]
    backorders(results) == ["w": 4] && fill_rate(results) == 33
}

test "arguments become stock and orders" {
    let request = try parse_request(["w", "3", "order", "a", "2", "all", "w", "1", "g", "2"])
    request == Request { stock = ["w": 3], orders = [order("a", 2, true, [line("w", 1), line("g", 2)])] }
}

test "an unknown mode is reported" {
    try parse_request(["order", "a", "2", "some", "w", "1"]) recover {
        request: Request => false
        bad_mode(position, text) => position == 4 && text == "some"
        InputError => false
    }
}

test "the report has a line per order and three more" {
    var stock = ["w": 3]
    let results = try allocate([order("a", 1, false, [line("w", 2)])], stock)
    render(results, stock) == ["a complete w 2/2", "fill rate 100%", "backordered:", "left: w 1"]
}

test "a negative priority is rejected" {
    var stock = ["widget": 4]
    let orders = [order("a", 1, false, [line("widget", 1)]), order("b", -3, false, [])]
    try allocate(orders, stock) recover {
        results: List<OrderResult> => false
        negative_priority(id, priority) => id == "b" && priority == -3 && stock == ["widget": 4]
        OrderError => false
    }
}

test "a duplicate id is reported before a negative priority" {
    var stock = ["widget": 4]
    let orders = [order("a", 1, false, [line("widget", 1)]), order("a", -1, false, [line("widget", 1)])]
    try allocate(orders, stock) recover {
        results: List<OrderResult> => false
        duplicate_id(id) => id == "a"
        OrderError => false
    }
}

test "a priority of zero is allowed" {
    var stock = ["widget": 4]
    let results = try allocate([order("a", 0, false, [line("widget", 1)])], stock)
    results[0].fill == Fill.complete
}
