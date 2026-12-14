module programs.list_shadowed_names.keyword_like_loop_names

// A loop variable may itself be called in, all, any, count or sum.

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    var total = 0
    for in in [1, 2] { total += in * 10000 }
    for all in [a] { total += all * 1000 }
    for any in 0 .. 2 { total += any * 100 }
    for count in [[a]] { total += length(count) * 10 }
    for sum in [a] { total += sum }
    return total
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
