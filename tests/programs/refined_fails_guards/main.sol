module programs.refined_fails_guards

enum OrderError {
    empty_order,
    bad_quantity(quantity: Int64),
    over_budget(by: Int64),
}

type Quantity = refined Int64 where self > 0 && self <= 99 fails OrderError.bad_quantity(self)

record Order {
    quantity: Quantity,
    unit_price: Int64,
}

// A guard line, then a refined construction in the body: both fail with OrderError.
// The pattern lines allow the body's errors.
function order(quantity: Int64, unit_price: Int64, budget: Int64) -> Order
effects { fails<OrderError> }
fails {
    OrderError.empty_order when quantity == 0
    bad_quantity(_)
    over_budget(_)
}
{
    let checked = try Quantity(quantity)
    let cost = checked.value * unit_price
    if cost > budget { fail OrderError.over_budget(cost - budget) }
    return Order { quantity = checked, unit_price = unit_price }
}

// The same with only the guard: the refined error breaks the fails contract.
function strict_order(quantity: Int64, unit_price: Int64, budget: Int64) -> Order
effects { fails<OrderError> }
fails {
    OrderError.empty_order when quantity == 0
}
{
    let checked = try Quantity(quantity)
    let cost = checked.value * unit_price
    if cost > budget { fail OrderError.over_budget(cost - budget) }
    return Order { quantity = checked, unit_price = unit_price }
}

// Spends from an inout budget; a failure leaves the budget unchanged.
function spend(budget: inout Int64, quantity: Int64, unit_price: Int64) -> ()
effects { fails<OrderError> }
{
    // A unit price above 10000 selects strict_order with the price less 10000.
    let placed = if unit_price > 10000 {
        try strict_order(quantity, unit_price - 10000, budget)
    } else {
        try order(quantity, unit_price, budget)
    }
    budget -= placed.quantity.value * placed.unit_price
}

function describe(quantity: Int64, unit_price: Int64) -> Int64 effects { pure } {
    var budget = 1000
    try spend(budget, quantity, unit_price) recover {
        empty_order => { return 0 - 1 }
        bad_quantity(quantity) => { return 0 - 100000 - quantity }
        over_budget(by) => { return 0 - 1000000 - by }
        () => { }
    }
    return budget
}

/// The value main prints.
public function launch(quantity: Int64, unit_price: Int64) -> Int64 effects { pure } {
    return describe(quantity, unit_price)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, quantity: Int64, unit_price: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(quantity, unit_price)) + "\n")
    return 0
}
