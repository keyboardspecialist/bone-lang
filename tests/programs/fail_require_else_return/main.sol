module programs.fail_require_else_return

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    require a > 0 else { return 0 - 1 }
    require b > 0 else { return 0 - 2 }
    return a / b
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
