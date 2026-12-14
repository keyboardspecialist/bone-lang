module programs.prelude_own_declarations_win.own_list_type

record List { first: Int64, rest: Int64 }

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    let pair = List { first = n, rest = 2 }
    let real = [n, n, n]
    return pair.first * 10 + length(real)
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
