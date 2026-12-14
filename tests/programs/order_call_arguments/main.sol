module programs.order_call_arguments

function pick(first: Int64, second: Int64) -> Int64 effects { pure } {
    return first
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return pick(100 / a, 9223372036854775807 + b)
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
