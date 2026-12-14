module programs.entry_refined_arguments

// A refined argument is checked as it is read, wherever it is nested, and
// before the program starts: a value the predicate rejects, or a predicate
// that fails on the value, is an argument error.
type Share = refined Int64 where 100 / self >= 1

record Split {
    first: Share,
    second: Share,
}

@entry
public function launch(console: capability Console, split: Split, rest: List<Share>) -> ()
effects { console.write<console> } {
    var total = split.first.value + split.second.value
    for share in rest { total += share.value }
    console.write("total: " + to_text(total) + "\n")
}
