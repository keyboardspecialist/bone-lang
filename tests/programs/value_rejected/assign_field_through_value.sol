module programs.value_rejected.assign_field_through_value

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

function f(origin: Origin) -> Int64 effects { pure } {
    var copy = origin
    copy.value.x = 3
    return copy.value.x
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
