module programs.trait_implementation_fewer_effects

record Meters {
    value: Int64,
}

trait Measure {
    function size(self: Self) -> Int64 effects { panic }
}

/// Declares fewer effects than the trait: a pure implementation.
implementation Measure for Meters {
    function size(self: Self) -> Int64 effects { pure } { return self.value }
}

/// Declares exactly the trait's effects.
implementation Measure for Int64 {
    function size(self: Self) -> Int64 effects { panic } {
        if self < 0 { panic("negative size") }
        return self
    }
}

/// A call through the bound is charged the trait's effects.
function measure<T: Measure>(value: T) -> Int64 effects { panic } {
    return value.size()
}

/// A call on the concrete type is charged the implementation's effects.
function direct(value: Meters) -> Int64 effects { pure } {
    return value.size()
}

@entry
public function main(console: capability Console, a: Int64) -> Int64
effects { console.write<console>, panic } {
    let meters = Meters { value = a }
    console.write(to_text(direct(meters)) + " " + to_text(measure(meters)) + " "
        + to_text(measure(a)) + "\n")
    return 0
}
