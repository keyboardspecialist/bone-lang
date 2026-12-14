module programs.quantifier_in_conditions_and_values

enum Shape {
    polygon(sides: List<Int64>),
    dot,
}

function classify(shape: Shape) -> Int64 effects { pure } {
    return match shape {
        polygon(sides) if length(sides) == 3 && all s in sides { s == sides[0] } => 1
        polygon(sides) if any s in sides { s <= 0 } => -1
        polygon(sides) if count s in sides { s == sides[0] } == length(sides) => 2
        polygon(sides) => 3
        dot => 0
    }
}

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    let sides = [n, n, 3]
    if scenario == 0 {
        return classify(Shape.polygon(sides))
    }
    if scenario == 1 {
        return classify(Shape.polygon([n, n, n, n]))
    }
    if scenario == 2 {
        // Quantifiers as operands of arithmetic and comparisons.
        return (sum s in sides { s }) * 2 - count s in sides { s == 3 } + (sum s in sides { s }) / 3
    }
    if scenario == 3 {
        var steps = 0
        while any s in sides { s > steps } decreases { 100 - steps } {
            steps += 1
            if steps >= 100 { break }
        }
        return steps
    }
    let flag = all s in sides { s > 0 } == any s in sides { s > 5 }
    if flag { return 1 }
    return 0
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, n)) + "\n")
    return 0
}
