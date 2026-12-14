module programs.record_fields

record Point {
    x: Int64,
    y: Int64,
}

record Segment {
    start: Point,
    finish: Point,
    closed: Bool,
}

function length_squared(segment: Segment) -> Int64 effects { pure } {
    let dx = segment.finish.x - segment.start.x
    let dy = segment.finish.y - segment.start.y
    return dx * dx + dy * dy
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let origin = Point { x = 0, y = 0 }
    let segment = Segment { start = origin, finish = Point { y = b, x = a }, closed = a == b }
    if segment.closed { return 0 - length_squared(segment) }
    return length_squared(segment)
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
