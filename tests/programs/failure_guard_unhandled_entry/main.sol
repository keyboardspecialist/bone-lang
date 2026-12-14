module programs.failure_guard_unhandled_entry

enum LaunchError {
    too_big(by: Int64),
    negative,
}

record Rejected {
    code: Int64,
    reason: Text,
}

function validate(code: Int64) -> Int64
effects { fails<Rejected>, fails<Text>, fails<Int64> }
fails {
    Rejected { code = code, reason = "reserved" } when code == 13
    "unlucky" when code == 4
    code * 10 when code > 1000
}
{
    return code
}

function doubled(code: Int64) -> Int64 effects { fails<Rejected>, fails<Text>, fails<Int64> } {
    return try validate(code) * 2
}

// The entry point has guards of its own; its body lets the errors of validate through.
/// The value main prints.
public function launch(kind: Int64, value: Int64) -> Int64
effects { fails<LaunchError>, fails<Rejected>, fails<Text>, fails<Int64> }
fails {
    LaunchError.too_big(value - 100) when kind == 1 && value > 100
    LaunchError.negative when value < 0
    Rejected
    Text
    Int64
}
{
    if kind == 2 { return try doubled(value) }
    return try validate(value)
}

test "validated" try validate(7) == 7

test "guard failure is a failed test" try validate(13) == 13

test "guard failure through a caller" try doubled(4) == 8

test "guard failure recovered" try validate(4) recover {
    message: Text => { if message == "unlucky" { 44 } else { 0 } }
} == 44

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, kind: Int64, value: Int64) -> Int64
effects { console.write<console>, fails<LaunchError>, fails<Rejected>, fails<Text>, fails<Int64> } {
    console.write(to_text(try launch(kind, value)) + "\n")
    return 0
}
