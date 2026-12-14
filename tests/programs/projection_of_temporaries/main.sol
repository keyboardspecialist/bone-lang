module programs.projection_of_temporaries

record Point {
    x: Int64,
    y: Int64,
}

function make(x: Int64, y: Int64) -> Point effects { pure } {
    return Point { x = x, y = y }
}

function pair(x: Int64, y: Int64) -> (Point, (Int64, Int64)) effects { pure } {
    return (make(x, y), (y, x))
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let direct = make(a, b).y
    let nested = pair(a, b).0.x + pair(a, b).1.0 * 10
    let literal = (a, (b, a + b)).1.1
    return direct * 10000 + nested * 100 + literal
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
