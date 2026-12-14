module programs.distinct_types

type Meters = distinct Int64
type Label = distinct Text

record Reading {
    distance: Meters,
    label: Label,
}

function longer(left: Meters, right: Meters) -> Bool effects { pure } {
    return left != right
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let first = Reading { distance = Meters(a), label = Label("first") }
    let second = Reading { distance = Meters(b), label = Label("first") }
    var result = 0
    if first.distance == second.distance { result += 1 }
    if longer(first.distance, second.distance) { result += 10 }
    if first.label == second.label { result += 100 }
    if first == second { result += 1000 }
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
