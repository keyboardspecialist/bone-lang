module programs.list_refined_elements

// Lists of refined values: every element was checked when it was built, so
// a list of Percent never holds 101. try Percent(x) inside a loop recovers
// from the values that do not fit.

enum PercentError {
    out_of_range(value: Int64),
}

type Percent = refined Int64 where self >= 0 && self <= 100 fails PercentError.out_of_range(self)

function total(xs: List<Percent>) -> Int64 effects { pure } {
    var sum = 0
    for x in xs { sum += x.value }
    return sum
}

/// The value main prints.
public function launch(which: Int64, a: Int64) -> Int64 effects { pure } {
    var marks = [Percent(10), Percent(90)]
    if which == 0 {
        // Values that do not fit are counted instead of kept.
        var rejected = 0
        for value in [a, a * 2, a * 3] {
            let mark = try Percent(value) recover {
                out_of_range(bad) => {
                    rejected += 1
                    continue
                }
            }
            marks += [mark]
        }
        return total(marks) * 10 + rejected
    }
    if which == 1 {
        marks[1] = Percent(marks[1].value + a)
        return total(marks)
    }
    let more = [Percent(a)]
    return total(marks + more)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, a)) + "\n")
    return 0
}
