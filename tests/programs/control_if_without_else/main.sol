module programs.control_if_without_else

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = 0
    if a > 0 {
        total += 1
    }
    if b > 0 {
        total += 10
    } else if b < 0 {
        total += 100
    }
    if a > b {
        if a > 100 {
            return 0 - 1
        }
        total += 1000
    }
    return total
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
