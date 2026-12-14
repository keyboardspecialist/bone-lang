module programs.record_update

public enum Status {
    open,
    settled,
}

public record Point {
    x: Int64,
    y: Int64,
}

public record Order {
    id: Int64,
    status: Status,
    total: Int64,
    origin: Point,
}

record Bag {
    name: Text,
    items: List<Int64>,
    count: Int64,
}

type Span = refined Point where self.x <= self.y

type Corner = distinct Point

public function settled(order: Order) -> Order effects { pure }
ensures { result == old(order) with { status = Status.settled, total = 0 } } {
    return order with { status = Status.settled, total = 0 }
}

/// Forgets to clear the total, which its contract catches.
public function settled_badly(order: Order) -> Order effects { pure }
ensures { result == old(order) with { status = Status.settled, total = 0 } } {
    return order with { status = Status.settled }
}

function widened(span: Span, end: Int64) -> Span effects { pure } {
    return span with { y = end }
}

function describe(order: Order) -> Text effects { pure } {
    let status = match order.status {
        open => "open"
        settled => "settled"
    }
    return to_text(order.id) + " " + status + " " + to_text(order.total) + " ("
    + to_text(order.origin.x) + ", " + to_text(order.origin.y) + ")"
}

/// Changing a record after updating it, or the update after, changes only
/// the one changed.
function independent(count: Int64) -> Text effects { pure } {
    var bag = Bag { name = "a", items = [1, 2], count = 0 }
    let copy = bag with { count = count }
    bag.name += "b"
    bag.items[0] = 9
    var other = copy with { name = copy.name + "z" }
    other.items[1] = 7
    let same = if copy == bag with { name = "a", items = [1, 2], count = count } { "same" } else { "different" }
    return bag.name + " " + copy.name + " " + other.name + " " + to_text(bag.items[0])
    + to_text(copy.items[0]) + to_text(copy.items[1]) + to_text(other.items[1]) + " "
    + to_text(copy.count) + " " + same + "\n"
}

/// The lines main prints for one scenario.
public function launch(scenario: Int64, amount: Int64) -> Text effects { pure } {
    let order = Order { id = 7, status = Status.open, total = amount, origin = Point { x = 1, y = 2 } }
    if scenario == 0 {
        let moved = order with { total = order.total + 1 }
        return describe(order) + "\n" + describe(moved) + "\n"
    }
    if scenario == 1 {
        let changed = order with { id = 8, total = 0 - amount, status = Status.settled }
        return describe(changed) + "\n"
    }
    if scenario == 2 {
        let nested = order with { origin = order.origin with { x = amount } }
        return describe(nested) + "\n"
    }
    if scenario == 3 {
        return describe(settled(order)) + "\n"
    }
    if scenario == 4 {
        return describe(settled_badly(order)) + "\n"
    }
    if scenario == 6 {
        return independent(amount)
    }
    if scenario == 7 {
        let corner = Corner(Point { x = 1, y = 2 }) with { x = amount }
        return to_text(corner.value.x) + " " + to_text(corner.value.y) + "\n"
    }
    let span = widened(Span(Point { x = 0, y = 5 }), amount)
    return to_text(span.value.y) + "\n"
}

@entry
public function main(console: capability Console, scenario: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(launch(scenario, amount))
    return 0
}
