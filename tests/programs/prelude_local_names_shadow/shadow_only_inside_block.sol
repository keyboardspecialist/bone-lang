module programs.prelude_local_names_shadow.shadow_only_inside_block

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n, n]
    var total = 0
    if n > 0 {
        let length = 100
        total += length
    }
    return total + length(xs)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n)) + "\n")
    return 0
}
