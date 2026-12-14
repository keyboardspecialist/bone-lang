module programs.for_range_basic

// for i in low .. high visits low, low + 1, ..., high - 1; nothing when
// low >= high. The result is count * 1000000 + sum + first * 1000.

/// The value main prints.
public function launch(low: Int64, high: Int64) -> Int64 effects { pure } {
    var count = 0
    var sum = 0
    var first = -1
    for i in low .. high {
        if count == 0 { first = i }
        count += 1
        sum += i
    }
    return count * 1000000 + sum + first * 1000
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, low: Int64, high: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(low, high)) + "\n")
    return 0
}
