module programs.list_shadowed_names.own_list_type

// A record named List hides the prelude type name; list literals and
// indexing do not depend on the name.

record List { n: Int64 }

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, 2, 3]
    let own = List { n = 4 }
    var total = 0
    for x in xs { total += x }
    return own.n * 100 + total + xs[0]
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a)) + "\n")
    return 0
}
