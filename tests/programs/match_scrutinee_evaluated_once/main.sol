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

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return match make(a, 100 / b) {
        first(value) => value
        second(value) => 0 - value
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
