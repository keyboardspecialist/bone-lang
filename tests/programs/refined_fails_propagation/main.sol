module programs.refined_fails_propagation

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 && self <= 1000000 fails choose(self)

function choose(amount: Int64) -> MoneyError effects { pure } {
    if amount < 0 { return MoneyError.negative }
    return MoneyError.too_large(amount)
}

// No effects clause: fails<MoneyError> is inferred from the try.
function parse_price(amount: Int64) -> Cents {
    return try Cents(amount)
}

// Inferred through another inferred function.
function total(first: Int64, second: Int64) -> Int64 {
    let a = try parse_price(first)
    let b = try parse_price(second)
    return (try Cents(a.value + b.value)).value
}

// Declared explicitly.
function declared(amount: Int64) -> Int64 effects { fails<MoneyError> } {
    return (try Cents(amount)).value * 2
}

/// The value main prints.
public function launch(first: Int64, second: Int64) -> Int64 effects { fails<MoneyError> } {
    if first == 0 { return try declared(second) }
    let sum = try total(first, second)
    return sum
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, first: Int64, second: Int64) -> Int64
effects { console.write<console>, fails<MoneyError> } {
    console.write(to_text(try launch(first, second)) + "\n")
    return 0
}
