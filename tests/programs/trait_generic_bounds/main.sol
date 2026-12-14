module programs.trait_generic_bounds

record Meters {
    value: Int64,
}

trait Measure {
    function size(self: Self) -> Int64 effects { pure }
    function unit(self: Self) -> Text effects { pure }
}

implementation Measure for Meters {
    function size(self: Self) -> Int64 effects { pure } { return self.value }
    function unit(self: Self) -> Text effects { pure } { return "m" }
}

implementation Measure for Int64 {
    function size(self: Self) -> Int64 effects { pure } { return self * 2 }
    function unit(self: Self) -> Text effects { pure } { return "raw" }
}

implementation Measure for Bool {
    function size(self: Self) -> Int64 effects { pure } {
        if self { return 1 }
        return 0
    }
    function unit(self: Self) -> Text effects { pure } { return "flag" }
}

function measure<T: Measure>(value: T) -> Int64 effects { pure } {
    return value.size()
}

function unit_code<T: Measure>(value: T) -> Int64 effects { pure } {
    let unit = value.unit()
    if unit == "m" { return 100 }
    if unit == "raw" { return 10 }
    return 1
}

function describe<T: Measure>(value: T, copy: T) -> Int64 effects { pure } {
    return measure(value) * unit_code(copy)
}

function combined<A: Measure, B: Measure>(left: A, right: B) -> Int64 effects { pure } {
    return measure(left) * 1000 + measure(right)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return describe(Meters { value = a }, Meters { value = a }) * 1000000
        + describe(b, b) * 1000 + describe(a > b, a > b)
        + combined(a > b, Meters { value = b }) * 100000000 + combined(b, a < b) * 0
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
