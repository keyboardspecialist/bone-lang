module programs.list_literal_later_element_decides

/// An element whose type cannot be told on its own, such as `[]` or
/// `Option.none`, takes the type of the first element that has one, wherever
/// in the literal that element stands.

function describe(values: List<Option<Int64>>) -> Int64
effects { pure }
{
    return count value in values { value != Option.none }
}

/// The value main prints.
public function launch(a: Int64) -> Int64
effects { pure }
{
    let rows = [[], [a, a + 1], []]
    let choices = [Option.none, Option.some(a), Option.none]
    let tables = [[:], ["first": a], [:]]
    let pairs = [("none", Option.none), ("some", Option.some(a))]
    var total = length(rows) * 1000 + length(rows[0]) * 100 + length(rows[1]) * 10
    total += describe(choices) * 10000
    total += length(tables[0]) + tables[1]["first"]
    for pair in pairs {
        total += match pair {
            (name, some(value)) => value * length(name),
            (_, none()) => 100000
        }
    }
    return total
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
