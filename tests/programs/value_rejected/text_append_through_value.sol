module programs.value_rejected.text_append_through_value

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

type Label = distinct Text

function f(label: Label) -> Text effects { pure } {
    var copy = label
    copy.value += "!"
    return copy.value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
