module programs.list_shadowed_names.keyword_like_locals

// in, all, any, count and sum are ordinary names outside loop and
// quantifier headers.

function count_in(in: List<Int64>, all: Int64) -> Int64 effects { pure } {
    var count = 0
    for any in in {
        if any == all { count += 1 }
    }
    return count
}

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    let in = [a, 1, a, 2]
    var sum = 0
    for count in in { sum += count }
    let all = count_in(in, a)
    let any = count x in in { x == a }
    return sum * 100 + all * 10 + any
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
