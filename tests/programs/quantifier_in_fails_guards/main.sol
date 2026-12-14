module programs.quantifier_in_fails_guards

enum OrderError {
    empty,
    missing(item: Text),
    too_many,
}

// The total cost of an order; fails before running when the order is unusable.
function cost(order: Map<Text, Int64>, prices: Map<Text, Int64>) -> Int64
effects { fails<OrderError> }
fails {
    OrderError.empty when all (_, quantity) in order { quantity == 0 }
    OrderError.too_many when sum (_, quantity) in order { quantity } > 100
    OrderError.missing("some item") when any (item, _) in order { get(prices, item) == Option.none }
}
{
    return sum (item, quantity) in order { quantity * prices[item] }
}

/// The value main prints.
public function launch(apples: Int64, pears: Int64) -> Int64 effects { pure } {
    let prices = ["apple": 3, "pear": 5]
    var order = ["apple": apples, "pear": pears]
    if apples < 0 { order["plum"] = 1 }
    return try cost(order, prices) recover {
        empty => -1
        too_many => -2
        missing(item) => -1000 - length(item)
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, apples: Int64, pears: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(apples, pears)) + "\n")
    return 0
}
