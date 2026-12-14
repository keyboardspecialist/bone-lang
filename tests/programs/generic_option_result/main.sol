module programs.generic_option_result

enum Lookup {
    missing,
}

function both<A, B>(left: Option<A>, right: Option<B>) -> Option<(A, B)> effects { pure } {
    return match left {
        some(first) => match right {
            some(second) => Option.some((first, second))
            none => Option.none
        }
        none => Option.none
    }
}

function checked<T>(value: T, valid: Bool) -> T effects { fails<Text> }
ensures { valid }
fails { "invalid" when !valid }
{
    return value
}

function positive(value: Int64) -> Option<Int64> effects { pure } {
    if value > 0 { return Option.some(value) }
    return Option.none
}

function total(left: Int64, right: Int64) -> Int64
effects { fails<Text>, fails<Lookup> }
{
    let pair = try checked(both(positive(left), positive(right)), left != right)
    if pair == Option.none { fail Lookup.missing }
    if pair == Option.some((left, right)) { return left + right }
    return 0
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return try total(a, b) recover {
        missing => 0 - 1
        Text => 0 - 2
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
