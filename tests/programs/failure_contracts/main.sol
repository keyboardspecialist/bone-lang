module programs.failure_contracts

enum PaymentError {
    declined(code: Int64),
}

enum StatsError {
    skewed,
}

function deposit(balance: inout Int64, amount: Int64) -> Int64
effects { fails<PaymentError> }
requires { amount != 0 }
ensures {
    balance > old(balance)
    result == balance
}
fails { PaymentError.declined(amount) when amount < 0 }
{
    balance += amount
    if amount == 13 { return balance + 1 }
    return balance
}

function average(total: Int64, count: Int64) -> Int64
effects { fails<StatsError> }
requires { count != 0 }
fails { StatsError.skewed when total / count > 100 }
{
    return total / count
}

function ratio(total: Int64, count: Int64) -> Int64
effects { fails<StatsError> }
requires { count >= 0 }
ensures { result <= old(total / (count - 1)) }
fails { StatsError.skewed when total / count > 100 }
{
    if count <= 1 { return 0 }
    return total / count
}

function checked_square(value: Int64) -> Int64 effects { panic, fails<StatsError> } {
    if value < 0 { fail StatsError.skewed }
    if value > 1000 { panic "value out of range" }
    return value * value
}

/// The value main prints.
public function launch(rule: Int64, input: Int64) -> Int64 effects { panic } {
    if rule == 1 {
        var balance = 100
        let result = try deposit(balance, input) recover {
            declined(code) => { return 0 - balance }
        }
        return result
    }
    if rule == 2 {
        return try average(500, input) recover { skewed => 0 - 1 }
    }
    if rule == 3 {
        return try ratio(500, input) recover { skewed => 0 - 1 }
    }
    if rule == 4 {
        return try checked_square(input) recover { skewed => 0 - 1 }
    }
    return try checked_square(input) recover {
        skewed => { panic "negative input" }
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, input: Int64) -> Int64
effects { console.write<console>, panic } {
    console.write(to_text(launch(rule, input)) + "\n")
    return 0
}
