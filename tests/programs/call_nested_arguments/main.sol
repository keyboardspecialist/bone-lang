module programs.call_nested_arguments

function add(left: Int64, right: Int64) -> Int64 effects { pure } {
    return left + right
}

function twice(value: Int64) -> Int64 effects { pure } {
    return add(value, value)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return add(add(a, twice(b)), twice(add(a, b)))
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
