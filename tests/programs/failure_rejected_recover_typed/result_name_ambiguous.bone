module programs.failure_rejected_recover_typed.result_name_ambiguous

record Ready {
    count: Int64,
}

enum State {
    Ready,
    broken,
}

// Ready names the result type and a variant of the error enum State.
function prepare(value: Int64) -> Ready effects { fails<State> } {
    if value < 0 { fail State.Ready }
    if value > 100 { fail State.broken }
    return Ready { count = value }
}

function by_name(value: Int64) -> Int64 effects { pure } {
    return try prepare(value) recover {
        Ready => 1
        State => 0
    }
}

// Option names the result type Option<Int64> and the error type Option<Text>.
function lookup(value: Int64) -> Option<Int64> effects { fails<Option<Text>> } {
    if value < 0 { fail Option.some("negative") }
    return Option.some(value)
}

function by_generic_name(value: Int64) -> Int64 effects { pure } {
    return try lookup(value) recover {
        Option => 1
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
