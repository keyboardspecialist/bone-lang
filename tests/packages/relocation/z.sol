module relocation.composites

record Pair { left: Int64, right: Int64 }
enum Choice { yes(value: Pair), no }
capability Read { function read() -> Int64 effects { service.read<Self> } }

function identity<T>(value: T) -> T { return value }
function tuple_type(value: (Int64, Bool,)) -> (Int64, Bool) { return value }
function chosen(choice: Choice) -> Int64 effects { fails<Choice> }
    fails { Choice.no when choice == Choice.no, yes(Pair { left = item }) } {
    return match choice { yes(Pair { left = item }) if item > 0 => item, _ => { fail choice } }
}
function composite(value: Option<Int64>, choice: Choice, source: capability Read,
    provider: capability Read) -> Option<Int64>
    ensures { result == old(result) } {
    var local = -1
    local = identity<Int64>(Pair { left = 1, right = 2 }.left + 1)
    let selected = if true {
        match choice { yes(Pair { left = item }) if item > 0 => item, no => 0 }
    } else { 0 }
    let handled = handle service.read<source> with provider { source.read() }
    let propagated = try chosen(choice) recover {
        yes(Pair { left = item }) if item > 0 => item, other: Choice => 0
    }
    let tuple = (local, selected,)
    let projection = tuple.0
    panic "relocated panic"
    unreachable
    require true else { panic "relocated fallback" }
    return Option.some(selected + local + handled + propagated + projection)
}

test "relocated test" match true { true => true, false => false }
