module programs.call_depth_limit

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 } else { return 1 + descend(remaining - 1) }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return descend(a) + b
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
