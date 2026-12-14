module programs.prelude_own_declarations_win.own_length

// This module's length counts digits; it replaces every prelude length here.
function length(value: Int64) -> Int64 effects { pure } decreases { value } {
    if value < 10 { return 1 }
    return 1 + length(value / 10)
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    return length(n)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n)) + "\n")
    return 0
}
