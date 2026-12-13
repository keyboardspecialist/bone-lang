module programs.failure_rejected_impure_contexts

enum Problem {
    bad,
}

function risky(value: Int64) -> Bool effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value > 0
}

function measure(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value
}

type Checked = refined Int64 where try risky(self)

function in_requires(value: Int64) -> Int64 effects { pure }
requires { try risky(value) }
{
    return value
}

function in_ensures(value: Int64) -> Int64 effects { pure }
ensures { try risky(result) }
{
    return value
}

function in_fails_condition(value: Int64) -> Int64 effects { fails<Problem> }
fails { bad when try risky(value) }
{
    if value < 0 { fail Problem.bad }
    return value
}

function in_match_guard(value: Int64) -> Int64 effects { fails<Problem> } {
    return match value > 0 {
        true if try risky(value) => value
        _ => 1
    }
}

function in_recover_guard(value: Int64) -> Int64 effects { fails<Problem> } {
    return try measure(value) recover {
        bad if try risky(value) => 0
        bad => 1
    }
}

function in_loop(value: Int64) -> Int64 effects { fails<Problem> } {
    var count = 0
    while count < value invariant { try risky(count) } decreases { try measure(value - count) } {
        count += 1
    }
    return count
}

function in_unreachable(value: Int64) -> Int64 effects { fails<Problem> } {
    if value > 0 {
        return value
    }
    unreachable because { try risky(value) }
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
