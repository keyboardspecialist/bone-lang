module programs.control_shadowing

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let a = a + 1
    let result = {
        let a = a * 10
        let b = a + b
        b
    }
    return result + a + b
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
