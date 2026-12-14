module programs.refined_fails_error_expressions

record Rejection {
    value: Int64,
    reason: Text,
}

// The error is any pure expression of a data type.
type Code = refined Text where length(self) == 3 fails "bad code: " + self
type Pair = refined Int64 where self % 2 == 0 fails (self, self % 2)
type Rated = refined Int64 where self > 0 fails Rejection { value = self, reason = describe(self) }
type Unit = refined Int64 where self == 0 fails ()
// The error expression runs only when the predicate fails: here it divides by self,
// which is a defect for 0.
type Fraction = refined Int64 where self > 0 && self < 10 fails 100 / self

function describe(value: Int64) -> Text effects { pure } {
    if value == 0 { return "zero" }
    return "negative"
}

function code(input: Int64) -> Int64 effects { pure } {
    let text = "#" + to_text(input)
    return try Code(text) recover {
        message: Text => 0 - length(message)
        valid: Code => length(valid.value)
    }
}

function pair(input: Int64) -> Int64 effects { pure } {
    return try Pair(input) recover {
        (value, remainder) => value * 10 + remainder
        valid: Pair => valid.value
    }
}

function rated(input: Int64) -> Int64 effects { pure } {
    return try Rated(input) recover {
        Rejection { value = value, reason = reason } if reason == "zero" => 0 - 1000 - value
        rejection: Rejection => 0 - length(rejection.reason)
        valid: Rated => valid.value
    }
}

function unit(input: Int64) -> Int64 effects { pure } {
    return try Unit(input) recover {
        () => 0 - 1
        valid: Unit => valid.value
    }
}

function fraction(input: Int64) -> Int64 effects { pure } {
    return try Fraction(input) recover {
        quotient: Int64 => 0 - quotient
        valid: Fraction => valid.value
    }
}

/// The value main prints.
public function launch(selector: Int64, input: Int64) -> Int64 effects { pure } {
    if selector == 0 { return code(input) }
    if selector == 1 { return pair(input) }
    if selector == 2 { return rated(input) }
    if selector == 3 { return unit(input) }
    return fraction(input)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64, input: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector, input)) + "\n")
    return 0
}
