module programs.prelude_own_declarations_win.own_option_record

// A record named Option hides the prelude enum's name, but get still
// returns the prelude Option and its patterns still match.
record Option { value: Int64 }

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let mine = Option { value = n }
    let xs = [n]
    let found = match get(xs, 0) {
        some(v) => v
        none => 0
    }
    return mine.value + found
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
