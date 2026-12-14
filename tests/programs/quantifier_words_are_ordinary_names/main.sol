module programs.quantifier_words_are_ordinary_names

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Tally { count: Int64, sum: Int64, all: Bool, any: Bool, in: Text }

enum Mode {
    all,
    any(in: Int64),
}

function count(xs: List<Int64>) -> Int64 effects { pure } {
    return length(xs)
}

function sum(a: Int64, b: Int64) -> Int64 effects { pure } {
    return a + b
}

function any(in: Int64, all: Int64) -> Int64 effects { pure } {
    return in * all
}

function yes(b: Bool) -> Text effects { pure } {
    if b { return "true" }
    return "false"
}

// Calls the functions named count, sum and any; quantifiers still work here.
function functions_named_like_quantifiers() -> Text effects { pure } {
    let xs = [4, 5]
    let called = sum(count(xs), any(3, 7))
    let quantified = sum x in xs { count([x]) } + count x in xs { any(x, 1) > 4 }
    return to_text(called) + " " + to_text(quantified)
}

function describe(mode: Mode) -> Text effects { pure } {
    return match mode {
        all => "all"
        any(in) => "any " + to_text(in)
    }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var count = 0
    var sum = 0
    let in = [1, 2, 3]
    let all = true
    for x in in {
        count += 1
        sum += x
    }
    console.write(to_text(count) + " " + to_text(sum) + "\n")
    // Quantifiers still work next to variables of the same names.
    let quantified = sum x in in { x * count }
    let counted = count x in in { x > 1 }
    let every = all x in in { all }
    let some = any x in in { x == sum }
    console.write(to_text(quantified) + " " + to_text(counted) + " " + yes(every) + " " + yes(some) + "\n")
    let tally = Tally { count = count, sum = sum, all = all, any = false, in = "in" }
    console.write(to_text(tally.count) + " " + to_text(tally.sum) + " " + tally.in + "\n")
    // The bound name may itself be one of these words.
    let bound = sum count in in { count * 10 }
    let nested = all in in in { in > 0 }
    console.write(to_text(bound) + " " + yes(nested) + "\n")
    console.write(describe(Mode.all) + ", " + describe(Mode.any(4)) + ", " + functions_named_like_quantifiers() + "\n")
}
