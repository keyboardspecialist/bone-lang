module programs.list_length_get

// get(xs, i) is none for every index outside the list, including the Int64
// extremes; it never stops the program. The result is
// length * 1000 + the element, or -1 for none.

function lookup(xs: List<Int64>, index: Int64) -> Int64 effects { pure } {
    return match get(xs, index) {
        some(value) => value
        none => -1
    }
}

/// The value main prints.
public function launch(which: Int64, index: Int64) -> Int64 effects { pure } {
    let empty: List<Int64> = []
    let three = [10, 20, 30]
    let nested = [[1, 2], [], [3]]
    if which == 0 { return length(empty) * 1000 + lookup(empty, index) }
    if which == 1 { return length(three) * 1000 + lookup(three, index) }
    let inner = match get(nested, index) {
        some(row) => length(row)
        none => -1
    }
    return length(nested) * 1000 + inner
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, index: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, index)) + "\n")
    return 0
}
