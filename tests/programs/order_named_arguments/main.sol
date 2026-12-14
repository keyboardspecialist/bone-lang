module programs.order_named_arguments

function pick(first: Int64, second: Int64) -> Int64 effects { pure } {
    return second
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return pick(first = 9223372036854775807 + b, second = 100 / a)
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
