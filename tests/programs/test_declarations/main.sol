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

function checked(value: Int64) -> Result<Int64, Failure> effects { pure }
ensures { success => result >= 0 }
{
    if value < 0 { return err(Failure.negative) }
    return ok(value - 5)
}

function fail(message: Text) -> Bool effects { panic } {
    panic "deliberate failure"
}

function descend(remaining: Int64) -> Int64 effects { pure } {
    if remaining == 0 { return 0 }
    return 1 + descend(remaining - 1)
}

test "passes" norm(Point { x = 3, y = 4 }) == 25

test "evaluates to false" norm(Point { x = 1, y = 1 }) == 3

test "block body" {
    checked(10) == ok(5)
    && checked(0 - 1) == err(Failure.negative)
}

test "runtime overflow" norm(Point { x = 3037000500, y = 0 }) > 0

test "division by zero" 10 / (norm(Point { x = 0, y = 0 })) == 1

test "ensures violation" checked(2) == ok(0 - 3)

test "panic" fail("unused")

test "call depth" descend(100000) == 100000

test "label with \"quotes\" and café" descend(10) == 10
