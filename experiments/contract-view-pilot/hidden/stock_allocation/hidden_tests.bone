module allocation.hidden_tests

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
use allocation.plan.fill_of
use allocation.plan.fill_rate
use allocation.plan.validate
use allocation.stock.Order
use allocation.stock.OrderLine
use allocation.stock.by_priority
use allocation.stock.on_hand
use allocation.stock.take
use allocation.stock.total_units

function hidden_order(id: Text, priority: Int64, all_or_nothing: Bool, lines: List<OrderLine>) -> Order
effects { pure }
{
    return Order { id = id, priority = priority, all_or_nothing = all_or_nothing, lines = lines }
}

function hidden_line(sku: Text, quantity: Int64) -> OrderLine
effects { pure }
{
    return OrderLine { sku = sku, quantity = quantity }
}

function hidden_result(id: Text, requested: Int64, allocated: Int64) -> OrderResult
effects { pure }
{
    return OrderResult { id = id, fill = Fill.partial, lines = [LineResult { sku = "w", requested = requested, allocated = allocated }] }
}

test "hidden: fill rate rounds down" {
    fill_rate([hidden_result("a", 3, 2)]) == 66 && fill_rate([hidden_result("a", 8, 7)]) == 87
}

test "hidden: fill rate of nothing requested is 100" {
    let none: List<OrderResult> = []
    fill_rate(none) == 100
}

test "hidden: equal priorities keep their input order" {
    let orders = [
        hidden_order("x", 5, false, [hidden_line("w", 1)]),
        hidden_order("y", 5, false, [hidden_line("w", 1)]),
        hidden_order("z", 7, false, [hidden_line("w", 1)]),
    ]
    let ordered = by_priority(orders)
    ordered[0].id == "z" && ordered[1].id == "x" && ordered[2].id == "y"
}

test "hidden: taking an item that is not stocked adds no entry" {
    var stock = ["w": 1]
    let taken = take(stock, "ghost", 2)
    taken == 0 && stock == ["w": 1] && length(stock) == 1
}

test "hidden: taking everything leaves a zero entry" {
    var stock = ["w": 3, "g": 1]
    let taken = take(stock, "w", 3)
    taken == 3 && stock == ["w": 0, "g": 1]
}

test "hidden: validation reports the first problem in input order" {
    let orders = [hidden_order("a", 1, false, [hidden_line("w", 0)]), hidden_order("a", 2, false, [hidden_line("w", 1)])]
    try validate(orders) recover {
        bad_quantity(id, sku, quantity) => id == "a" && sku == "w" && quantity == 0
        OrderError => false
        () => false
    }
}

test "hidden: an empty order is rejected" {
    try validate([hidden_order("e", 1, false, [])]) recover {
        empty_order(id) => id == "e"
        OrderError => false
        () => false
    }
}

test "hidden: an item named twice in one order is rejected" {
    try validate([hidden_order("r", 1, false, [hidden_line("w", 1), hidden_line("g", 1), hidden_line("w", 2)])]) recover {
        repeated_sku(id, sku) => id == "r" && sku == "w"
        OrderError => false
        () => false
    }
}

test "hidden: a fillable all-or-nothing order ships and the rest goes to the next order" {
    var stock = ["w": 5]
    let orders = [hidden_order("low", 1, false, [hidden_line("w", 4)]), hidden_order("high", 9, true, [hidden_line("w", 3)])]
    let results = try allocate(orders, stock)
    results[0].id == "high" && results[0].fill == Fill.complete && results[1].id == "low" && results[1].lines[0].allocated == 2 && results[1].fill == Fill.partial && on_hand(stock, "w") == 0
}

test "hidden: an unfillable all-or-nothing order leaves stock for later orders" {
    var stock = ["w": 3]
    let orders = [hidden_order("big", 9, true, [hidden_line("w", 5)]), hidden_order("small", 1, false, [hidden_line("w", 2)])]
    let results = try allocate(orders, stock)
    results[0].fill == Fill.unfilled && results[1].fill == Fill.complete && stock["w"] == 1
}

test "hidden: an item that is not stocked is unfilled, not an error" {
    var stock = ["w": 3]
    let results = try allocate([hidden_order("a", 1, false, [hidden_line("ghost", 2)])], stock)
    results[0].fill == Fill.unfilled && results[0].lines[0].allocated == 0 && stock == ["w": 3]
}

test "hidden: allocation conserves units" {
    var stock = ["w": 6, "g": 2]
    let orders = [hidden_order("a", 1, false, [hidden_line("w", 4), hidden_line("g", 3)]), hidden_order("b", 2, false, [hidden_line("w", 4)])]
    let before = total_units(stock)
    let results = try allocate(orders, stock)
    let allocated = sum outcome in results { sum line in outcome.lines { line.allocated } }
    allocated == 8 && total_units(stock) == before - 8 && stock == ["w": 0, "g": 0]
}

test "hidden: fill of lines" {
    let half = [LineResult { sku = "w", requested = 3, allocated = 0 }, LineResult { sku = "g", requested = 2, allocated = 2 }]
    let full = [LineResult { sku = "w", requested = 3, allocated = 3 }]
    fill_of(half) == Fill.partial && fill_of(full) == Fill.complete
}

test "hidden: backorders follow the first shortfall" {
    let results = [
        OrderResult { id = "a", fill = Fill.partial, lines = [LineResult { sku = "w", requested = 5, allocated = 5 }, LineResult { sku = "g", requested = 2, allocated = 0 }] },
        OrderResult { id = "b", fill = Fill.partial, lines = [LineResult { sku = "w", requested = 3, allocated = 1 }, LineResult { sku = "g", requested = 1, allocated = 0 }] },
    ]
    backorders(results) == ["g": 3, "w": 2] && keys(backorders(results)) == ["g", "w"]
}

test "hidden: stock listed twice adds up" {
    let request = try parse_request(["w", "3", "g", "1", "w", "4"])
    request.stock == ["w": 7, "g": 1] && keys(request.stock) == ["w", "g"] && length(request.orders) == 0
}

test "hidden: negative stock is a bad number at its position" {
    try parse_request(["w", "3", "g", "-1"]) recover {
        bad_number(position, text) => position == 4 && text == "-1"
        InputError => false
        request: Request => false
    }
}

test "hidden: a negative order quantity is read and left to validation" {
    let request = try parse_request(["w", "5", "order", "a", "1", "any", "w", "-2"])
    request.orders[0].lines == [hidden_line("w", -2)]
}

test "hidden: a truncated order header is missing a value" {
    try parse_request(["order", "a", "1"]) recover {
        missing_value(position) => position == 4
        InputError => false
        request: Request => false
    }
}

test "hidden: the report lists backorders and keeps stock order" {
    var stock = ["w": 2, "g": 0]
    let results = try allocate([hidden_order("a", 1, false, [hidden_line("g", 1), hidden_line("w", 3)])], stock)
    render(results, stock) == ["a partial g 0/1 w 2/3", "fill rate 50%", "backordered: g 1 w 1", "left: w 0 g 0"]
}
