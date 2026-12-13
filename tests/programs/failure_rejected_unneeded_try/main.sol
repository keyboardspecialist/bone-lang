module programs.failure_rejected_unneeded_try

enum Shape {
    dot,
    line(length: Int64),
}

function plain(value: Int64) -> Int64 effects { pure } {
    return value + 1
}

function apply<effects R>(value: Int64, callback: function(Int64) -> Int64 effects R) -> Int64
effects { R }
{
    return try callback(value)
}

function call_plain(value: Int64) -> Int64 effects { pure } {
    return try plain(value)
}

function construct(value: Int64) -> Shape effects { pure } {
    return try Shape.line(value)
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return call_plain(a)
}
