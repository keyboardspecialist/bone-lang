module programs.variant_test

enum Status {
    pending,
    settled,
}

enum Shape {
    circle(radius: Int64),
    rectangle(width: Int64, height: Int64),
    empty,
}

record Order {
    id: Int64,
    status: Status,
}

function status_of(code: Int64) -> Status effects { pure } {
    if code == 0 { return Status.pending }
    return Status.settled
}

function shape_of(code: Int64) -> Shape effects { pure } {
    if code == 0 { return Shape.circle(2) }
    if code == 1 { return Shape.rectangle(width = 2, height = 3) }
    return Shape.empty
}

function bit(flag: Bool, weight: Int64) -> Int64 effects { pure } {
    return if flag { weight } else { 0 }
}

/// Settling an order that is not pending is a caller's error.
function settle(order: Order) -> Order effects { pure }
requires {
    order.status is pending
}
{
    return Order { id = order.id, status = Status.settled }
}

function shape_bits(shape: Shape) -> Int64 effects { pure } {
    let kind = bit(shape is circle(_), 1) + bit(shape is rectangle(_, _), 2)
    return kind + bit(shape is empty, 4) + bit(!(shape is empty), 8)
}

function option_bits(value: Option<Shape>, flag: Option<Bool>) -> Int64 effects { pure } {
    let present = bit(value is some(_), 1) + bit(value is none, 2)
    let nested = bit(value is some(circle(_)), 4) + bit(value is some(empty()), 8)
    return present + nested + bit(flag is some(true), 16) + bit(flag is some(false), 32)
}

function pair_bits(pair: (Status, Bool), order: Order) -> Int64 effects { pure } {
    var bits = bit(pair is (settled(), true), 1)
    if (order is Order { status = pending() }) {
        bits = bits + 2
    }
    if order.status is settled && !(pair is (_, false)) {
        bits = bits + 4
    }
    return bits
}

/// Prints the variant tests over the arguments, then settles an order whose
/// status is the second argument's.
public function launch(console: borrow capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    let shape = shape_of(a)
    let wrapped = if b == 0 { Option.none } else { Option.some(shape) }
    let flag = if b == 0 { Option.none } else { Option.some(b > 0) }
    let order = Order { id = a, status = status_of(b) }
    let pair = pair_bits((status_of(a), b > 0), order)
    for value in [shape_bits(shape), option_bits(wrapped, flag), pair] {
        console.write(to_text(value) + "\n")
    }
    let settled = settle(order)
    return bit(settled.status is settled, 1)
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    let settled = launch(console, a, b)
    console.write(to_text(settled) + "\n")
    return 0
}
