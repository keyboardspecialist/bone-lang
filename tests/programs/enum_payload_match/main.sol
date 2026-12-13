module programs.enum_payload_match

enum Shape {
    circle(radius: Int64),
    rectangle(width: Int64, height: Int64),
    empty,
}

function area(shape: Shape) -> Int64 effects { pure } {
    return match shape {
        circle(radius) => 3 * radius * radius
        rectangle(width, height) => width * height
        empty => 0
    }
}

function make(kind: Int64, size: Int64) -> Shape effects { pure } {
    if kind == 0 { return Shape.circle(size) }
    if kind == 1 { return Shape.rectangle(height = size + 1, width = size) }
    return Shape.empty
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return area(make(a, b))
}
