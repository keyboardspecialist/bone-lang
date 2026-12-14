module programs.function_values_as_data

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Rule {
    name: Text,
    apply: function(Int64) -> Int64 effects { pure },
}

record Combiner {
    f: function(Int64, Int64) -> Int64 effects { pure },
}

enum Step {
    map(rule: Rule),
    combine(combiner: Combiner, other: Int64),
    stop,
}

function double(value: Int64) -> Int64 effects { pure } { return value * 2 }
function increment(value: Int64) -> Int64 effects { pure } { return value + 1 }
function negate(value: Int64) -> Int64 effects { pure } { return 0 - value }
function add(left: Int64, right: Int64) -> Int64 effects { pure } { return left + right }
function label(value: Int64) -> Text effects { pure } { return "#" + to_text(value) }

function run(step: Step, value: Int64) -> Int64 effects { pure } {
    return match step {
        map(rule) => rule.apply(rule.apply(value))
        combine(combiner, other) => combiner.f(value, other)
        stop => value
    }
}

function compose_choice(first: Bool) -> function(Int64) -> Int64 effects { pure }
effects { pure } {
    if first { return double }
    return increment
}

function apply_n(f: function(Int64) -> Int64 effects { pure }, times: Int64, value: Int64) -> Int64
effects { pure }
requires { times >= 0 }
{
    var result = value
    var left = times
    while left > 0 decreases { left } {
        result = f(result)
        left -= 1
    }
    return result
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // Copied and called any number of times.
    let f = double
    let g = f
    console.write(to_text(f(1) + g(2) + f(g(3))) + "\n")

    // Called in a loop and passed around.
    console.write(to_text(apply_n(f, 10, 1)) + " " + to_text(apply_n(compose_choice(false), 5, 0)) + "\n")

    // Stored in a record, read and replaced through the field.
    var rule = Rule { name = "double", apply = double }
    let saved = rule
    rule.apply = negate
    rule.name = "negate"
    console.write(saved.name + " " + to_text(saved.apply(21)) + ", " + rule.name + " "
        + to_text(rule.apply(21)) + "\n")

    // In a tuple and in enum payloads.
    let pair = (increment, label)
    console.write(pair.1(pair.0(41)) + "\n")
    let steps = (Step.map(saved), Step.combine(Combiner { f = add }, 100), Step.stop)
    console.write(to_text(run(steps.0, 5)) + " " + to_text(run(steps.1, 5)) + " "
        + to_text(run(steps.2, 5)) + "\n")

    // A var of function type is reassigned, also inside a loop.
    var op: function(Int64) -> Int64 effects { pure } = increment
    var total = 0
    var round = 0
    while round < 6 decreases { 6 - round } {
        total = op(total)
        if round % 2 == 0 { op = double } else { op = increment }
        round += 1
    }
    console.write(to_text(total) + "\n")
}
