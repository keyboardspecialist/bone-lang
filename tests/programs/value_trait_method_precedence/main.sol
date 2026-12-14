module programs.value_trait_method_precedence

type Cents = distinct Int64
type Score = refined Int64 where self >= 0
type Plain = distinct Int64

// A trait method named value takes precedence over reading the underlying value.
trait Valued {
    function value(self: borrow Self) -> Int64 effects { pure }
}

implementation Valued for Cents {
    function value(self: borrow Self) -> Int64 effects { pure } {
        return 1000
    }
}

implementation Valued for Score {
    function value(self: borrow Self) -> Int64 effects { pure } {
        return 2000
    }
}

function total<T: Valued>(item: T) -> Int64 effects { pure } {
    return item.value()
}

/// The value main prints.
public function launch(input: Int64) -> Int64 effects { pure } {
    let cents = Cents(input)
    let score = Score(input)
    // Plain has no such method, so .value is its Int64.
    return cents.value() + score.value() + total(cents) + Plain(input).value
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, input: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(input)) + "\n")
    return 0
}
