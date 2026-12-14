module programs.trait_self_result

record Meters {
    value: Int64,
}

trait Grow {
    function grown(self: Self, by: Int64) -> Self effects { pure }
    function maybe(self: Self) -> Option<Self> effects { pure }
    function pair(self: Self, other: Self) -> (Self, Int64) effects { pure }
    function size(self: Self) -> Int64 effects { pure }
}

implementation Grow for Meters {
    function grown(self: Self, by: Int64) -> Self effects { pure } {
        return Meters { value = self.value + by }
    }
    function maybe(self: Self) -> Option<Self> effects { pure } {
        if self.value > 0 { return Option.some(self) }
        return Option.none
    }
    function pair(self: Self, other: Self) -> (Self, Int64) effects { pure } {
        return (Meters { value = self.value + other.value }, other.value)
    }
    function size(self: Self) -> Int64 effects { pure } { return self.value }
}

implementation Grow for Int64 {
    function grown(self: Self, by: Int64) -> Self effects { pure } { return self * by }
    function maybe(self: Self) -> Option<Self> effects { pure } { return Option.some(self) }
    function pair(self: Self, other: Self) -> (Self, Int64) effects { pure } {
        return (self - other, 1)
    }
    function size(self: Self) -> Int64 effects { pure } { return self }
}

function twice<T: Grow>(value: T, by: Int64) -> T effects { pure } {
    return value.grown(by).grown(by)
}

function maybe_size<T: Grow>(value: T) -> Option<Int64> effects { pure } {
    return match value.maybe() {
        some(inner) => Option.some(inner.size())
        none => Option.none
    }
}

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    let m = Meters { value = a }
    let p = m.pair(m)
    return twice(m, 2).size() * 10000 + twice(a, 3) * 100 + (if maybe_size(m) == Option.some(a) { 7 } else { 0 }) + p.0.size() + p.1
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a)) + "\n")
    return 0
}
