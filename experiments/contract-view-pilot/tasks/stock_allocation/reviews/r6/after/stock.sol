module allocation.stock

/// One line of an order: how many units of which item.
public record OrderLine {
    sku: Text,
    quantity: Int64,
}

/// A customer order. Orders with a higher priority are served first. An
/// all-or-nothing order ships complete or not at all.
public record Order {
    id: Text,
    priority: Int64,
    all_or_nothing: Bool,
    lines: List<OrderLine>,
}

/// Whether no item in stock has a negative count.
public function valid_stock(stock: Map<Text, Int64>) -> Bool
effects { pure }
{
    return all (_, units) in stock { units >= 0 }
}

/// The units of sku on hand; 0 for an item the warehouse does not stock.
public function on_hand(stock: Map<Text, Int64>, sku: Text) -> Int64
effects { pure }
{
    return match get(stock, sku) {
        some(units) => units
        none => 0
    }
}

/// The number of units on hand over all items.
public function total_units(stock: Map<Text, Int64>) -> Int64
effects { pure }
ensures { result == sum (_, units) in stock { units } }
{
    return sum (_, units) in stock { units }
}

/// The smaller of two counts.
function smaller(left: Int64, right: Int64) -> Int64
effects { pure }
{
    return if left < right { left } else { right }
}

/// Takes up to quantity units of sku out of stock and returns how many were
/// taken. Other items are not touched.
public function take(stock: inout Map<Text, Int64>, sku: Text, quantity: Int64) -> Int64
effects { pure }
requires {
    quantity > 0
    valid_stock(stock)
}
ensures {
    result == smaller(quantity, on_hand(old(stock), sku))
    on_hand(stock, sku) == on_hand(old(stock), sku) - result
    all (other, units) in old(stock) { other == sku || stock[other] == units }
    valid_stock(stock)
}
{
    let available = on_hand(stock, sku)
    let taken = smaller(quantity, available)
    if taken > 0 {
        stock[sku] = available - taken
    }
    return taken
}

/// The orders, highest priority first.
public function by_priority(orders: List<Order>) -> List<Order>
effects { pure }
ensures {
    length(result) == length(orders)
    all index in 1 .. length(result) { result[index - 1].priority >= result[index].priority }
}
{
    var remaining = orders
    var ordered: List<Order> = []
    while length(remaining) > 0 decreases { length(remaining) } {
        var best = 0
        for index in 1 .. length(remaining) {
            if remaining[index].priority > remaining[best].priority {
                best = index
            }
        }
        ordered += [remaining[best]]
        var rest: List<Order> = []
        for index in 0 .. length(remaining) {
            if index != best {
                rest += [remaining[index]]
            }
        }
        remaining = rest
    }
    return ordered
}
