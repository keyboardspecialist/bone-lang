module programs.match_scrutinee_evaluated_once

enum Choice {
    first(value: Int64),
    second(value: Int64),
}

function make(kind: Int64, value: Int64) -> Choice effects { pure }
requires { value != 13 }
{
    if kind == 0 { return Choice.first(value) }
    return Choice.second(value)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return match make(a, 100 / b) {
        first(value) => value
        second(value) => 0 - value
    }
}
