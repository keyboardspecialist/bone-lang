module programs.result_ensures_outcomes

enum Failure {
    rejected,
}

function settle(amount: Int64, mode: Int64) -> Result<Int64, Failure> effects { pure }
ensures {
    success => result >= old(amount)
    failure => old(amount) < 100
}
{
    if mode == 0 { return ok(amount + 1) }
    if mode == 1 { return ok(amount - 1) }
    return err(Failure.rejected)
}

function code(value: Result<Int64, Failure>) -> Int64 effects { pure } {
    if value == err(Failure.rejected) { return 0 - 1 }
    if value == ok(11) { return 11 }
    return 0
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return code(settle(a, b))
}
