module relocation.seed

record SeedPair { value: Int64 }
enum SeedChoice { some(value: Int64), none }
capability SeedRead { function read() -> Int64 effects { seed.read<Self> } }

function seed_identity<T>(value: T) -> T { return value }
function seed_checked(choice: SeedChoice) -> Int64 effects { fails<SeedChoice> }
    fails { none when choice == SeedChoice.none } {
    return match choice { some(item) => item none => { fail SeedChoice.none } }
}
function seed(value: Option<Int64>, choice: SeedChoice) -> Option<Int64>
    ensures { result == old(result) } {
    let pair = SeedPair { value = 1 }
    let selected = match choice { some(item) => item none => 0 }
    let item = try seed_checked(choice) recover { some(extra) => extra none => 0 }
    return Option.some(seed_identity<Int64>(pair.value + selected + item))
}
