module programs.failure_guard_callbacks_traits_generics

enum QuotaError {
    exceeded(by: Int64),
}

enum RangeError {
    out_of_range(index: Int64),
    same,
}

record Order {
    units: Int64,
}

function charge(units: Int64) -> Int64
effects { fails<QuotaError> }
fails { QuotaError.exceeded(units - 100) when units > 100 }
{
    return units * 3
}

// The callback type declares the failure.
function bill(units: Int64, pricing: function(Int64) -> Int64 effects { fails<QuotaError> }) -> Int64
effects { fails<QuotaError> } {
    return try pricing(units) + 1
}

// The callback's effects are an open row R.
function apply<effects R>(value: Int64, callback: function(Int64) -> Int64 effects R) -> Int64
effects { R } {
    return callback(value + 1) * 10
}

trait Priced {
    function price(self: Self) -> Int64 effects { fails<QuotaError> }
}

// A trait method cannot have contracts: it calls the guarded function instead.
implementation Priced for Order {
    function price(self: Self) -> Int64 effects { fails<QuotaError> } {
        return try charge(self.units)
    }
}

function total<T: Priced>(first: T, second: T) -> Int64 effects { fails<QuotaError> } {
    return try first.price() + try second.price()
}

// A generic function with guards of its own, one of them comparing two values of type T.
function choose<T>(index: Int64, first: T, second: T) -> T
effects { fails<RangeError> }
fails {
    RangeError.out_of_range(index) when index < 0 || index > 1
    RangeError.same when first == second
}
{
    if index == 0 { return first }
    return second
}

function range_code(error: RangeError) -> Int64 effects { pure } {
    return match error {
        out_of_range(index) => 0 - 1000 - index
        same => 0 - 2000
    }
}

function text_choice(index: Int64, first: Text, second: Text) -> Int64 effects { pure } {
    let picked = try choose(index, first, second) recover {
        error: RangeError => { return range_code(error) }
    }
    if picked == "left" { return 1 }
    return 2
}

// mode 1: function value; 2: open effect row; 3: trait method through a bounded generic;
// 4: generic guards on Int64; 5, 6: generic guards on Text; 7: trait method failure unhandled
/// The value main prints.
public function launch(mode: Int64, value: Int64) -> Int64
effects { fails<QuotaError> } {
    if mode == 1 { return try bill(value, charge) recover { exceeded(by) => 0 - by } }
    if mode == 2 { return try apply(value, charge) recover { exceeded(by) => 0 - by } }
    if mode == 3 {
        return try total(Order { units = value }, Order { units = 10 }) recover {
            exceeded(by) => 0 - by
        }
    }
    if mode == 4 {
        return try choose(value, 7, 9) recover { error: RangeError => range_code(error) }
    }
    if mode == 5 { return text_choice(value, "left", "right") }
    if mode == 6 { return text_choice(value, "same", "same") }
    return try total(Order { units = 10 }, Order { units = value })
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, value: Int64) -> Int64
effects { console.write<console>, fails<QuotaError> } {
    console.write(to_text(try launch(mode, value)) + "\n")
    return 0
}
