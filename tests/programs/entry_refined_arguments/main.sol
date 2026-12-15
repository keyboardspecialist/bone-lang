module programs.entry_refined_arguments

// The program checks the refined values among its arguments before its body
// runs: in parameter order, depth first in the order a value holds them
// (fields in declaration order, items in order), each one's representation
// before the value itself. A value the predicate rejects is a refinement
// violation that names the argument; a predicate that fails on the value is
// that failure.
type Share = refined Int64 where 100 / self >= 1

record Split {
    first: Share,
    second: Share,
}

type Ordered = refined Split where self.first.value <= self.second.value

record Wrap<T> {
    item: T,
}

enum Plan {
    nothing,
    even(split: Ordered),
    named(shares: Map<Text, Share>),
    paired(pair: (Share, Wrap<Share>)),
}

@entry
public function launch(console: capability Console, split: Split, plan: Plan, rest: List<Share>) -> ()
effects { console.write<console> } {
    var total = split.first.value + split.second.value
    for share in rest { total += share.value }
    console.write("total: " + to_text(total) + "\n")
}
