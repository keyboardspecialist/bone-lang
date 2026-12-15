module programs.failure_rejected_recover_arms

enum Problem {
    missing,
    invalid(code: Int64),
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value == 0 { fail Problem.missing }
    if value < 0 { fail Problem.invalid(value) }
    return value
}

function flag(value: Int64) -> Int64 effects { fails<Bool> } {
    if value < 0 { fail value < -10 }
    return value
}

function missing_variant(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        missing => 0
    }
}

function one_bool(value: Int64) -> Int64 effects { pure } {
    return try flag(value) recover {
        true => 0
    }
}

function only_guarded(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        missing if value == 0 => 0
        invalid(code) if code < 0 => code
    }
}

function wrong_arm_type(value: Int64) -> Int64 effects { pure } {
    return try risky(value) recover {
        missing => true
        invalid(code) => code
    }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
