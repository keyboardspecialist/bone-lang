module programs.value_rejected.on_record

record Point {
    x: Int64,
    y: Int64,
}

enum Color {
    red,
}

type UserId = distinct Int64
type Origin = distinct Point
type Percent = refined Int64 where self >= 0 && self <= 100

function f(point: Point) -> Int64 effects { pure } {
    return point.value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
