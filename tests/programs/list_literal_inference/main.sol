module programs.list_literal_inference

// Where an empty list `[]` takes its element type from, and how a non-empty
// literal takes it from its first element.

type UserId = distinct Int64

record Holder { items: List<Int64>, names: List<Text> }

enum Shape {
    many(sizes: List<Int64>),
}

function total(xs: List<Int64>) -> Int64 effects { pure } {
    var sum = 0
    for x in xs { sum += x }
    return sum
}

// From the return type.
function nothing() -> List<Text> effects { pure } { return [] }

function sizes(shape: Shape) -> List<Int64> effects { pure } {
    return match shape {
        many(sizes) => sizes
    }
}

/// The value main prints.
public function launch(a: Int64) -> Int64 effects { pure } {
    // From a declared binding type.
    let declared: List<Int64> = []
    // From record fields and an enum payload.
    let holder = Holder { items = [], names = [] }
    let shape = Shape.many([])
    // From an assignment target.
    var assigned = [a, a]
    assigned = []
    // From the other operand of + and ==.
    let left = [] + [a]
    let right = [a, 2] + []
    let same = [a] == []
    let different = [] != [a]
    // From a tuple or Option with a declared type.
    let pair: (List<Int64>, Int64) = ([], 1)
    let maybe: Option<List<Int64>> = Option.some([])
    // Inner lists: the outer type is declared, or the first element says it.
    let nested: List<List<Int64>> = [[], [a], []]
    let inferred = [[a], [], [1, 2]]
    // A generic variant needs the first element to fix the type.
    let options = [Option.some(a), Option.none]
    let typed: List<Option<Int64>> = [Option.none, Option.some(a)]
    let ids = [UserId(1), UserId(a)]
    // An if with one empty branch takes the type of the other.
    let chosen = if a > 0 { [] } else { [a, a, a] }
    var score = total([]) + length(nothing()) + length(declared)
    score = score * 10 + length(holder.items) + length(holder.names) + length(sizes(shape))
    score = score * 10 + length(assigned)
    score = score * 10 + length(left) + length(right)
    if same { score += 1000 }
    if different { score += 10000 }
    score = score * 10 + length(pair.0)
    match maybe {
        some(value) => { score = score * 10 + length(value) + 1 }
        none => { score = score * 10 }
    }
    score = score * 10 + length(nested) + length(nested[1])
    score = score * 10 + length(inferred) + length(inferred[2])
    score = score * 10 + length(options) + length(typed)
    score = score * 10 + ids[1].value
    return score * 10 + length(chosen)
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
