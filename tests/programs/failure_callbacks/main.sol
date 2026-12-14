module programs.failure_callbacks

enum QuotaError {
    exceeded(by: Int64),
}

function charge(units: Int64) -> Int64 effects { fails<QuotaError> } {
    if units > 100 { fail QuotaError.exceeded(units - 100) }
    return units * 3
}

function discount(units: Int64) -> Int64 effects { pure } {
    return units / 2
}

function apply<effects R>(value: Int64, callback: function(Int64) -> Int64 effects R) -> Int64
effects { R } {
    let adjusted = callback(value + 1)
    return adjusted * 10
}

function forward<effects R>(value: Int64, callback: function(Int64) -> Int64 effects R) -> Int64
effects { R } {
    return apply(value * 2, callback) + 1
}

function bill_twice(first: Int64, second: Int64) -> Int64 {
    let pricing = charge
    let first_price = try pricing(first)
    let second_price = try pricing(second)
    return first_price * 1000 + second_price
}

function bill_or_refund(units: Int64) -> Int64 effects { pure } {
    let pricing = charge
    return try pricing(units) recover { exceeded(by) => 0 - by }
}

function applied_charge(units: Int64) -> Int64 {
    return try apply(units, charge)
}

/// The value main prints.
public function launch(mode: Int64, units: Int64) -> Int64 effects { fails<QuotaError> } {
    if mode == 1 { return try bill_twice(units, units * 2) }
    if mode == 2 { return bill_or_refund(units) }
    if mode == 3 { return try applied_charge(units) }
    if mode == 4 { return try apply(units, charge) recover { exceeded(by) => 0 - by } }
    if mode == 5 { return try forward(units, charge) recover { exceeded(by) => 0 - by } }
    return apply(units, discount)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, units: Int64) -> Int64
effects { console.write<console>, fails<QuotaError> } {
    console.write(to_text(try launch(mode, units)) + "\n")
    return 0
}
