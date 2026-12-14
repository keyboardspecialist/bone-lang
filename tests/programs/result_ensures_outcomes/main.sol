module programs.result_ensures_outcomes

enum Failure {
    rejected,
}

function settle(amount: Int64, mode: Int64) -> Int64 effects { fails<Failure> }
ensures { result >= old(amount) }
fails { Failure.rejected when mode >= 2 && amount < 100 }
{
    if mode == 0 { return amount + 1 }
    if mode == 1 { return amount - 1 }
    if mode == 3 { return amount }
    fail Failure.rejected
}

function code(amount: Int64, mode: Int64) -> Int64 effects { pure } {
    let value = try settle(amount, mode) recover {
        rejected => { return 0 - 1 }
    }
    if value == 11 { return 11 }
    return 0
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return code(a, b)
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
