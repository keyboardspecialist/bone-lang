module programs.failure_rejected_error_types

capability Clock {
    function now() -> Int64 effects { pure } { return 0 }
}

record Callback {
    run: function(Int64) -> Int64 effects { pure },
}

function generic<T>(value: T) -> T effects { fails<T> } {
    return value
}

function holds_function(value: Int64) -> Int64 effects { fails<Callback> } {
    return value
}

function capability_error(value: Int64) -> Int64 effects { fails<capability Clock> } {
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
