module programs.inout_contracts

function withdraw(balance: inout Int64, amount: Int64) -> Int64 effects { pure }
requires { amount > 0 && balance >= amount }
ensures { balance == old(balance) - amount && result == balance }
{
    balance -= amount
    return balance
}

function broken(balance: inout Int64, amount: Int64) -> Int64 effects { pure }
ensures { balance == old(balance) - amount }
{
    balance -= amount + 1
    return balance
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var balance = a
    let left = withdraw(balance, b)
    if left > 100 { return broken(balance, 1) }
    return balance * 1000 + left
}
