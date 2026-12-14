module programs.arith_comparisons

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var flags = 0
    if a < b { flags += 1 } else { () }
    if a <= b { flags += 10 } else { () }
    if a > b { flags += 100 } else { () }
    if a >= b { flags += 1000 } else { () }
    if a == b { flags += 10000 } else { () }
    if a != b { flags += 100000 } else { () }
    return flags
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
