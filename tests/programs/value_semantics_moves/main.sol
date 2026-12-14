module programs.value_semantics_moves.main

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point {
    x: Int64,
    y: Int64,
}

record Pair<T> {
    left: T,
    right: T,
}

record Step {
    label: Text,
    run: function(Int64) -> Int64 effects { pure },
}

function twice<T>(value: T) -> Pair<T> effects { pure } {
    return Pair { left = value, right = value }
}

function same<T>(left: T, right: T) -> Bool effects { pure } {
    let copy = left
    return copy == right && left == copy
}

function pick<T>(first: Bool, pair: Pair<T>) -> T effects { pure } {
    let kept = pair
    if first { return pair.left }
    return kept.right
}

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

function say(console: borrow capability Console, text: Text) -> ()
effects { console.write<console> }
{
    console.write(text)
}

function finish(console: capability Console) -> () effects { console.write<console> } {
    console.write("done\n")
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    let point = Point { x = 1, y = 2 }
    let pair = twice(point)
    let again = twice(point)
    var moved = point
    moved.x = 10
    if same(pair, again) && same(pair.left, point) && !same(moved, point) {
        say(console, "data is copied\n")
    }
    if pick(true, pair) == pick(false, pair) { say(console, "generic values are data\n") }
    let step = Step { label = "double", run = double }
    let copy = step
    if step.run(1) == 2 && copy.run(2) == 4 && step.label == "double" {
        say(console, "a record with a function field is copied\n")
    }
    let result = step.run(copy.run(21)) / 2
    finish(console)
    return result
}
