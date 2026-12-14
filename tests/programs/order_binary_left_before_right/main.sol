module programs.order_binary_left_before_right

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return 100 / a + 100 / b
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
