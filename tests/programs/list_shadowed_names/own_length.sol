module programs.list_shadowed_names.own_length

// A module's own `length` hides every prelude `length`; `get` as a local
// variable hides the prelude `get` in its scope; indexing still works.

function length(n: Int64) -> Int64 effects { pure } { return n * 2 }

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    let get = 5
    let xs = [1, 2, 3]
    return length(a) + get + xs[2]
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
