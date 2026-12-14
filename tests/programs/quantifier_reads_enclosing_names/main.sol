module programs.quantifier_reads_enclosing_names

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Limits { low: Int64, high: Int64 }

function within(xs: List<Int64>, limits: Limits) -> Int64 effects { pure } {
    return count x in xs { x >= limits.low && x <= limits.high }
}

function scaled_total(xs: List<Int64>, factor: Int64) -> Int64 effects { pure } {
    let offset = factor * 10
    return sum x in xs { x * factor + offset }
}

function squares(n: Int64) -> List<Int64> effects { pure } {
    var out: List<Int64> = []
    for i in 1 .. n + 1 { out += [i * i] }
    return out
}

function threshold() -> Int64 effects { pure } { return 10 }

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let xs = [5, 12, 7, 20]
    console.write(to_text(within(xs, Limits { low = 6, high = 15 })) + " " + to_text(scaled_total(xs, 2)) + "\n")
    // A var read in the body sees its current value each time the quantifier runs.
    var limit = 0
    var seen = ""
    while limit < 25 decreases { 25 - limit } {
        seen += to_text(count x in xs { x > limit }) + " "
        limit += 6
    }
    console.write(seen + "\n")
    // Sources that are function results and literals; bodies that call functions.
    console.write(to_text(sum s in squares(4) { s }) + " " + to_text(count s in squares(10) { s > threshold() * threshold() }) + "\n")
    console.write(to_text(sum x in [1, 2, 3] { x * x }) + " " + to_text(sum (k, v) in ["one": 1, "three": 3] { length(k) * v }) + "\n")
    // Bodies that read loop variables of an enclosing for.
    for row in [[1, 2], [3, 4, 5]] {
        console.write(to_text(sum x in row { x * length(row) }) + " ")
    }
    console.write("\n")
    // A body may use if, match and blocks with let as long as it stays pure.
    let labels = ["a": Option.some(1), "b": Option.none, "c": Option.some(5)]
    let present = sum (_, value) in labels { match value {
        some(n) => n
        none => 0
    } }
    let tiered = sum x in xs { if x > 10 { 2 } else { 1 } }
    let doubled = sum x in xs { {
        let twice = x * 2
        twice - x
    } }
    console.write(to_text(present) + " " + to_text(tiered) + " " + to_text(doubled) + "\n")
}
