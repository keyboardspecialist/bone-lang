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
fails { declined(code) when amount < 0 }
{
    balance += amount
    if amount < 0 { fail PaymentError.declined(amount) }
    if amount == 13 { return balance + 1 }
    return balance
}

function average(total: Int64, count: Int64) -> Int64
effects { fails<StatsError> }
requires { count != 0 }
fails { skewed when total / count > 100 }
{
    if total / count > 100 { fail StatsError.skewed }
    return total / count
}

function ratio(total: Int64, count: Int64) -> Int64
effects { fails<StatsError> }
requires { count >= 0 }
ensures { result <= old(total / (count - 1)) }
fails { skewed when total / count > 100 }
{
    if count <= 1 { return 0 }
    if total / count > 100 { fail StatsError.skewed }
    return total / count
}

function checked_square(value: Int64) -> Int64 effects { panic, fails<StatsError> } {
    if value < 0 { fail StatsError.skewed }
    if value > 1000 { panic "value out of range" }
    return value * value
}

@entry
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
