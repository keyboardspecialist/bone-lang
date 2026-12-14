module programs.control_nested_loops

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var outer = 0
    var count = 0
    while outer < a decreases { a - outer } {
        var inner = 0
        loop decreases { b - inner } {
            if inner >= b { break } else { () }
            inner += 1
            if inner == outer { continue } else { () }
            count += 1
        }
        outer += 1
    }
    return count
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
