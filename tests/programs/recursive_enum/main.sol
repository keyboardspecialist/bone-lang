module programs.recursive_enum

enum Chain {
    link(value: Int64, rest: Option<Chain>),
}

function build(length: Int64) -> Option<Chain> effects { pure } decreases { length } {
    if length == 0 { return Option.none }
    return Option.some(Chain.link(length, build(length - 1)))
}

function head(chain: Chain) -> Int64 effects { pure } {
    return match chain {
        link(value, _) => value
    }
}

function first(chain: Option<Chain>) -> Option<Int64> effects { pure } {
    return match chain {
        some(present) => Option.some(head(present))
        none => Option.none
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if build(a) == build(b) { result += 1 }
    if first(build(a)) == Option.some(a) { result += 10 }
    if first(build(0)) == Option.none { result += 100 }
    return result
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
