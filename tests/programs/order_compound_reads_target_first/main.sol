module programs.order_compound_reads_target_first

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = a
    total += {
        total = 100
        b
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
