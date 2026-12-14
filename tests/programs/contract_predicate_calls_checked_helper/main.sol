module programs.contract_predicate_calls_checked_helper

function terminal(v: Int64) -> Int64 effects { pure } {
    return 8 / v
}

function helper(v: Int64) -> Bool effects { pure }
requires { v != -2 }
ensures { result == (old(v) > 0) }
decreases { v }
{
    if v == 5 {
        return helper(v - 1)
    } else {
        return terminal(v) > 0
    }
}

function core(v: Int64) -> Int64 effects { pure }
requires { v != -4 }
ensures {
    helper(result)
    helper(old(v))
}
{
    return v - 1
}

function old_core(v: Int64) -> Int64 effects { pure }
requires { v != -4 }
ensures { helper(old(v)) }
{
    return 4
}

@entry
public function launch(v: Int64, old_only: Bool) -> Int64 effects { pure } {
    if old_only { return old_core(v) } else { return core(v) }
}
