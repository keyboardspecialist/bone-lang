module programs.control_block_updates_outer_var

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = 0
    {
        let temporary = a * b
        total = temporary + 1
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
