module programs.value_deep_nesting

/// A value nested as deep as the program builds it.
enum Chain {
    end,
    link(head: Int64, tail: Chain),
}

record Holder {
    label: Text,
    chain: Chain,
}

enum Problem {
    deep(chain: Chain),
}

function build(depth: Int64) -> Chain effects { pure } decreases { depth } {
    if depth == 0 { return Chain.end }
    return Chain.link(depth, build(depth - 1))
}

function top(chain: Chain) -> Int64 effects { pure } {
    return match chain {
        end => 0
        link(head, tail) => head
    }
}

function passed(holder: Holder) -> Holder effects { pure } {
    return Holder { label = holder.label + "!", chain = holder.chain }
}

function check(chain: Chain, failing: Bool) -> Chain effects { fails<Problem> } {
    if failing { fail Problem.deep(chain) }
    return chain
}

/// The value main prints.
public function launch(depth: Int64, failing: Bool) -> Int64 effects { fails<Problem> } {
    let chain = build(depth)
    let copy = chain
    let holder = passed(Holder { label = "deep", chain = copy })
    let checked = try check(holder.chain, failing)
    var result = top(checked)
    if checked == chain { result += 1000000 }
    if build(depth) == chain { result += 10000000 }
    if Chain.link(depth + 1, chain) != Chain.link(depth + 1, build(depth - 1)) {
        result += 100000000
    }
    let recovered = try check(chain, true) recover { deep(inner) => inner }
    if recovered == chain { result += 1000000000 }
    return result
}

@entry
public function main(console: capability Console, depth: Int64, failing: Bool) -> Int64
effects { console.write<console>, fails<Problem> } {
    console.write(to_text(try launch(depth, failing)) + "\n")
    return 0
}
