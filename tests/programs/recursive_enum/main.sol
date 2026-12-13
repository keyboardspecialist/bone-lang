module programs.recursive_enum

enum Chain {
    link(value: Int64, rest: Option<Chain>),
}

function build(length: Int64) -> Option<Chain> effects { pure } {
    if length == 0 { return none() }
    return some(Chain.link(length, build(length - 1)))
}

function head(chain: Chain) -> Int64 effects { pure } {
    return match chain {
        link(value, _) => value
    }
}

function first(chain: Option<Chain>) -> Option<Int64> effects { pure } {
    let present = chain?
    return some(head(present))
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if build(a) == build(b) { result += 1 }
    if first(build(a)) == some(a) { result += 10 }
    if first(build(0)) == none() { result += 100 }
    return result
}
