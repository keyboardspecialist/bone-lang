module programs.value_of_distinct

record Point {
    x: Int64,
    y: Int64,
}

type UserId = distinct Int64
type Label = distinct Text
type Origin = distinct Point
type Span = distinct (Int64, Int64)
type Tagged<T> = distinct T
type Shifted = distinct Origin

function next(id: UserId) -> UserId effects { pure } {
    return UserId(id.value + 1)
}

function width(span: Span) -> Int64 effects { pure } {
    return span.value.1 - span.value.0
}

function unwrap<T>(tagged: Tagged<T>) -> T effects { pure } {
    return tagged.value
}

/// The value main prints.
public function launch(selector: Int64, input: Int64) -> Int64 effects { pure } {
    if selector == 0 { return next(next(UserId(input))).value }
    if selector == 1 { return length(Label("id-" + to_text(input)).value) }
    let origin = Origin(Point { x = input, y = input * 2 })
    if selector == 2 { return origin.value.x + origin.value.y }
    if selector == 3 { return width(Span((input, input * 10))) }
    if selector == 4 { return unwrap(Tagged<Int64>(input)) + Tagged<Point>(origin.value).value.y }
    if selector == 5 { return length(unwrap(Tagged<Label>(Label("héllo"))).value) }
    // .value of a distinct over a distinct gives the inner distinct value.
    let shifted = Shifted(origin)
    if shifted.value == origin { return shifted.value.value.y - input }
    return 0 - 1
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64, input: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector, input)) + "\n")
    return 0
}
