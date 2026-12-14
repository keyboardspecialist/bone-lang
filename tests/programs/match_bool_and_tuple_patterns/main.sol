module programs.match_bool_and_tuple_patterns

function describe(pair: (Bool, Bool)) -> Int64 effects { pure } {
    return match pair {
        (true, true) => 3,
        (true, false) => 2,
        (false, flag) => if flag { 1 } else { 0 },
    }
}

function single(flag: Bool) -> Int64 effects { pure } {
    return match flag {
        true => 10
        false => 20
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return describe((a > 0, b > 0)) + single(a > b)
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
