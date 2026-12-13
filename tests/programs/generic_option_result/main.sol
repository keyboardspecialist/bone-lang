module programs.generic_option_result

function both<A, B>(left: Option<A>, right: Option<B>) -> Option<(A, B)> effects { pure } {
    return match left {
        some(first) => match right {
            some(second) => Option.some((first, second))
            none => Option.none
        }
        none => Option.none
    }
}

function checked<T>(value: T, valid: Bool) -> Result<T, Text> effects { pure }
ensures {
    success => valid
    failure => !valid
}
{
    if valid { return ok(value) }
    return err("invalid")
}

function positive(value: Int64) -> Option<Int64> effects { pure } {
    if value > 0 { return Option.some(value) }
    return Option.none
}

function total(left: Int64, right: Int64) -> Result<Int64, Text> effects { pure } {
    let pair = checked(both(positive(left), positive(right)), left != right)?
    if pair == Option.none { return err("missing") }
    if pair == Option.some((left, right)) { return ok(left + right) }
    return ok(0)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if total(a, b) == err("missing") { return 0 - 1 }
    if total(a, b) == err("invalid") { return 0 - 2 }
    if total(a, b) == ok(a + b) { return a + b }
    return 0
}
