module programs.legacy_qualified_transported_result.body_divides_by_zero

enum Failure { failed }

function inner(value: Int64, route: Int64) -> Int64 effects { fails<Failure> }
ensures { result == old(value) + 1 && old(value) / (route - 1) < 0 }
fails { failed when route == 1 && value / route > 0 }
{
    if route == 3 {
        let quotient = value / 0
        return quotient
    } else {
        if route == 1 { fail Failure.failed }
        return if route == 2 { value + 2 } else { value + 1 }
    }
}

function outer(value: Int64, route: Int64) -> Int64 effects { fails<Failure> }
ensures { result == old(value) + 1 && old(value) / (route - 1) < 0 }
fails { failed when route == 1 && value / route > 0 }
{
    let transported = try inner(value, route)
    return transported
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try outer(41, 3) recover { failed => 0 - 1 }
    return if value == 41 { 42 } else { 0 }
}
