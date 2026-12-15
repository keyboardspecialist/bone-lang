module programs.failure_rejected_recover_typed.typed_binding_in_match

// name: Type is a recover arm only; a match arm is a pattern.
function matched(value: Int64) -> Int64 effects { pure } {
    return match value {
        number: Int64 => number
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
