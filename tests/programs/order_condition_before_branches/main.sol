module programs.order_condition_before_branches

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if 100 / a > 0 { return 100 / b } else { return 0 - 100 / b }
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
