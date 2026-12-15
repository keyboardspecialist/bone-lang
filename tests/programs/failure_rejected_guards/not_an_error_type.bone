module programs.failure_rejected_guards.not_an_error_type

// No effects clause: the error type is inferred from the guard and is a type parameter.
function checked<T>(value: T, flag: Bool) -> T
fails { value when flag }
{
    return value
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
