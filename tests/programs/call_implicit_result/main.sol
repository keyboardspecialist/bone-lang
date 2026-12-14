module programs.call_implicit_result

function largest(left: Int64, right: Int64) -> Int64 effects { pure } {
    if left > right { left } else { right }
}

function smallest(left: Int64, right: Int64) -> Int64 effects { pure } {
    let chosen = if left < right { left } else { right }
    chosen
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return largest(a, b) - smallest(a, b)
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
