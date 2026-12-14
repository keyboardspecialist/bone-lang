module programs.control_block_value

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let total = {
        let doubled = a * 2
        let shifted = doubled + b
        shifted * shifted
    }
    let nothing = {
        let ignored = total
    }
    if nothing == () { return total } else { return 0 }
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
