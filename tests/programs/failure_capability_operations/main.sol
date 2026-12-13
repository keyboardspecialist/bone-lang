module programs.failure_capability_operations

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

capability Ledger derives_from sink: capability Console {
    function withdraw(balance: Int64, amount: Int64) -> Int64
    effects { console.write<Self>, fails<FundsError>, fails<LockError> }
    requires { amount > 0 }
    fails {
        locked when balance < 0
        insufficient(short) when balance >= 0 && balance < amount
    }
    {
        sink.write("withdraw\n")
        if balance < 0 { fail LockError.locked }
        if balance < amount { fail FundsError.insufficient(amount - balance) }
        return balance - amount
    }
}

capability Teller derives_from ledger: capability Ledger {
    function pay(balance: Int64, amount: Int64) -> Int64
    effects { console.write<Self>, fails<FundsError> }
    fails { insufficient(short) when balance < amount }
    {
        return try ledger.withdraw(balance, amount) recover { locked => 0 }
    }

    function pay_with_fee(balance: Int64, amount: Int64) -> Int64
    effects { console.write<Self>, fails<FundsError>, fails<LockError> }
    fails { insufficient(short) when balance < amount }
    {
        return try ledger.withdraw(balance, amount + 1)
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
    if scenario == 1 {
        let ledger = Ledger { sink = console }
        return try ledger.withdraw(10, 25) recover {
            insufficient(short) => {
                let doubled = short * 2
                doubled + 1
            }
            locked => 99
        }
    }
    if scenario == 2 {
        console.write("paying\n")
        let teller = Teller { ledger = Ledger { sink = console } }
        return try teller.pay(10, 25)
    }
    let teller = Teller { ledger = Ledger { sink = console } }
    if scenario == 3 { return try teller.pay(0 - 5, 3) }
    if scenario == 4 { return try teller.pay_with_fee(10, 10) }
    return try teller.pay_with_fee(0 - 5, 3)
}
