module programs.value_rejected.on_option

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

function f(maybe: Option<Int64>) -> Int64 effects { pure } {
    return maybe.value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
