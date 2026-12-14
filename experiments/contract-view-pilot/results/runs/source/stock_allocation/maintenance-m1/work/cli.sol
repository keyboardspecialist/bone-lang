module allocation.cli

use allocation.plan.Fill
use allocation.plan.OrderError
use allocation.plan.OrderResult
use allocation.plan.allocate
use allocation.plan.backorders
use allocation.plan.fill_rate
use allocation.stock.Order
use allocation.stock.OrderLine
use allocation.stock.on_hand

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

/// Why the arguments do not describe stock and orders. Positions count
/// arguments from 1.
public enum InputError {
    missing_value(position: Int64),
    bad_number(position: Int64, text: Text),
    bad_mode(position: Int64, text: Text),
}

/// Stock on hand and the orders to serve from it.
public record Request {
    stock: Map<Text, Int64>,
    orders: List<Order>,
}

/// The whole number at index.
function number_at(words: List<Text>, index: Int64) -> Int64
effects { fails<InputError> }
{
    if index >= length(words) {
        fail InputError.missing_value(index + 1)
    }
    return match to_int(words[index]) {
        some(value) => value
        none => {
            fail InputError.bad_number(index + 1, words[index])
        }
    }
}

/// Reads `SKU UNITS ... order ID PRIORITY MODE SKU QUANTITY ...`: the stock
/// on hand, then the orders. MODE is `all` for an all-or-nothing order and
/// `any` otherwise. Units on hand are whole numbers of zero or more; an item
/// listed twice has its units added up.
public function parse_request(words: List<Text>) -> Request
effects { fails<InputError> }
ensures { all (_, units) in result.stock { units >= 0 } }
fails {
    missing_value(_)
    bad_number(_, _)
    bad_mode(_, _)
}
{
    var stock: Map<Text, Int64> = [:]
    var orders: List<Order> = []
    var index = 0
    while index < length(words) decreases { length(words) - index } {
        let word = words[index]
        if word == "order" {
            let priority = try number_at(words, index + 2)
            if index + 3 >= length(words) {
                fail InputError.missing_value(index + 4)
            }
            let mode = words[index + 3]
            if mode != "all" && mode != "any" {
                fail InputError.bad_mode(index + 4, mode)
            }
            orders += [Order { id = words[index + 1], priority = priority, all_or_nothing = mode == "all", lines = [] }]
            index += 4
        } else {
            let amount = try number_at(words, index + 1)
            if length(orders) > 0 {
                orders[length(orders) - 1].lines += [OrderLine { sku = word, quantity = amount }]
            } else if amount < 0 {
                fail InputError.bad_number(index + 2, words[index + 1])
            } else {
                stock[word] = on_hand(stock, word) + amount
            }
            index += 2
        }
    }
    return Request { stock = stock, orders = orders }
}

/// The report: one line per order in the order served, then the fill rate,
/// the backorders and what is left in stock.
public function render(results: List<OrderResult>, stock: Map<Text, Int64>) -> List<Text>
effects { pure }
ensures { length(result) == length(results) + 3 }
{
    var lines: List<Text> = []
    for outcome in results {
        var line = outcome.id + match outcome.fill {
            complete => " complete"
            partial => " partial"
            unfilled => " unfilled"
        }
        for item in outcome.lines {
            line += " " + item.sku + " " + to_text(item.allocated) + "/" + to_text(item.requested)
        }
        lines += [line]
    }
    lines += ["fill rate " + to_text(fill_rate(results)) + "%"]
    var missing = "backordered:"
    for (sku, units) in backorders(results) {
        missing += " " + sku + " " + to_text(units)
    }
    var left = "left:"
    for (sku, units) in stock {
        left += " " + sku + " " + to_text(units)
    }
    return lines + [missing, left]
}

/// What to print for an error.
function explain(error: OrderError) -> Text
effects { pure }
{
    return match error {
        duplicate_id(id) => "order " + id + " appears twice"
        negative_priority(id, priority) => "order " + id + " has negative priority " + to_text(priority)
        empty_order(id) => "order " + id + " has no lines"
        bad_quantity(id, sku, quantity) => "order " + id + " asks for " + to_text(quantity) + " of " + sku
        repeated_sku(id, sku) => "order " + id + " names " + sku + " twice"
    }
}

/// Allocates the stock and orders given as arguments and prints the report.
/// Returns 0, or 2 when the arguments cannot be read or the orders are invalid.
@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    let request = try parse_request(words) recover {
        missing_value(position) => {
            console.write("error: argument " + to_text(position) + " is missing\n")
            return 2
        }
        bad_number(position, text) => {
            console.write("error: argument " + to_text(position) + " should be a number, not " + text + "\n")
            return 2
        }
        bad_mode(position, text) => {
            console.write("error: argument " + to_text(position) + " should be all or any, not " + text + "\n")
            return 2
        }
    }
    var stock = request.stock
    let results = try allocate(request.orders, stock) recover {
        error: OrderError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    for line in render(results, stock) {
        console.write(line + "\n")
    }
    return 0
}
