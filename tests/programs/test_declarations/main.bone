module programs.test_declarations

record Point {
    x: Int64,
    y: Int64,
}

enum Failure {
    negative,
}

function norm(point: Point) -> Int64 effects { pure } {
    return point.x * point.x + point.y * point.y
}

function checked(value: Int64) -> Int64 effects { fails<Failure> }
ensures { result >= 0 }
{
    if value < 0 { fail Failure.negative }
    return value - 5
}

function refuse(message: Text) -> Bool effects { panic } {
    panic "deliberate failure"
}

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 }
    return 1 + descend(remaining - 1)
}

test "passes" norm(Point { x = 3, y = 4 }) == 25

test "evaluates to false" norm(Point { x = 1, y = 1 }) == 3

test "block body" {
    try checked(10) == 5
    && try checked(0 - 1) recover { negative => 0 - 1 } == 0 - 1
}

test "runtime overflow" norm(Point { x = 3037000500, y = 0 }) > 0

test "division by zero" 10 / (norm(Point { x = 0, y = 0 })) == 1

test "ensures violation" try checked(2) == 0 - 3

test "panic" refuse("unused")

test "call depth" descend(100000) == 100000

test "label with \"quotes\" and café" descend(10) == 10

test "unhandled failure" try checked(0 - 1) == 0
