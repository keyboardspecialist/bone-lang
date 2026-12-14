module programs.value_rejected.assign_distinct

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

function f(id: UserId) -> Int64 effects { pure } {
    var copy = id
    copy.value = 5
    return copy.value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
