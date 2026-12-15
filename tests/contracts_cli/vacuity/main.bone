module vacuity.main

use vacuity.types.Count

/// A meaningful contract: nothing here is reported.
public function larger(a: Int64, b: Int64) -> Int64
effects { pure }
requires { a != b }
ensures {
    result >= a
    result >= b
}
{
    if a > b {
        return a
    }
    return b
}

/// Conditions that do not depend on the call.
public function constant(value: Int64) -> Int64
effects { pure }
requires { 1 + 1 == 2 }
ensures {
    true
    result == value
}
{
    return value
}

/// Restates the refinement of its parameter and of its result.
public function restated(count: Count) -> Count
effects { pure }
requires { count.value > 0 && count.value <= 1000 }
ensures { result.value > 0 }
{
    return count
}

/// Bounds no tighter than the refinement, and one that is tighter.
public function bounds(count: Count) -> Count
effects { pure }
requires { count.value >= -5 }
ensures {
    result.value != 0 && result.value < 5000
    result.value <= count.value
}
{
    return count
}

/// A parameter named like the refinement's subject is not its subject.
public function unrefined(value: Int64) -> Int64
effects { pure }
requires { value > 0 }
ensures { result > 0 }
{
    return value
}

/// No postcondition although it returns a value.
public function unchecked(value: Int64) -> Int64 effects { pure } {
    return value + 1
}

/// No postcondition and a fails block: still reported.
public function checked(value: Int64) -> Int64
effects { fails<Problem> }
fails { Problem.negative when value < 0 }
{
    return value
}

/// Returns nothing and changes nothing: no postcondition could say more.
public function ignore(value: Int64) -> () effects { pure } {
}

/// Changes its argument: a postcondition could say how.
public function bump(value: inout Int64) -> () effects { pure } {
    value = value + 1
}

public enum Problem {
    negative,
}

function hidden(value: Int64) -> Int64 effects { pure } ensures { true } {
    return value
}
