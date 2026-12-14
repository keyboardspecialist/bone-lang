module programs.failure_guard_capability_operations

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

enum FundsError {
    insufficient(short: Int64),
}

enum LockError {
    locked,
}

// The body writes "withdraw": no output means a guard failed before it ran.
capability Ledger derives_from sink: capability Console {
    function withdraw(balance: Int64, amount: Int64) -> Int64
    effects { console.write<Self>, fails<FundsError>, fails<LockError> }
    requires { amount > 0 }
    fails {
        LockError.locked when balance < 0
        FundsError.insufficient(amount - balance) when balance < amount
    }
    {
        sink.write("withdraw\n")
        return balance - amount
    }
}

// pay has a guard of its own and lets insufficient from the ledger through.
capability Teller derives_from ledger: capability Ledger {
    function pay(balance: Int64, amount: Int64) -> Int64
    effects { console.write<Self>, fails<FundsError> }
    fails {
        FundsError.insufficient(amount + 40) when balance == 0
        insufficient(_)
    }
    {
        return try ledger.withdraw(balance, amount) recover { locked => 0 }
    }
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects {
    console.write<console>, process.arguments.count<arguments>,
    fails<FundsError>, fails<LockError>
} {
    let scenario = arguments.count()
    if scenario == 0 {
        let teller = Teller { ledger = Ledger { sink = console } }
        let rest = try teller.pay(100, 30)
        return try teller.pay(rest, 20)
    }
    if scenario <= 2 {
        let ledger = Ledger { sink = console }
        var balance = 10
        if scenario == 2 { balance = 0 - 5 }
        return try ledger.withdraw(balance, 25) recover {
            insufficient(short) => short * 2 + 1
            locked => 99
        }
    }
    if scenario == 3 {
        console.write("paying\n")
        let teller = Teller { ledger = Ledger { sink = console } }
        return try teller.pay(10, 25)
    }
    if scenario == 4 {
        let teller = Teller { ledger = Ledger { sink = console } }
        return try teller.pay(0 - 5, 3) + 7
    }
    if scenario == 5 {
        let teller = Teller { ledger = Ledger { sink = console } }
        return try teller.pay(0, 5) recover { insufficient(short) => short }
    }
    let ledger = Ledger { sink = console }
    return try ledger.withdraw(0 - 5, 0)
}
