module programs.order_aggregate_construction

enum Shape {
    rectangle(width: Int64, height: Int64),
    dot,
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if a == 0 {
        let tuple = (100 / b, 9223372036854775807 + 1)
        return 1
    }
    if a == 1 {
        let shape = Shape.rectangle(width = 9223372036854775807 + 1, height = 100 / b)
        return 2
    }
    if a == 2 {
        let wrapped = Option.some((100 / b, Option.some(9223372036854775807 + 1)))
        return 3
    }
    return 0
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
