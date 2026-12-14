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

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var balance = a
    let left = withdraw(balance, b)
    if left > 100 { return broken(balance, 1) }
    return balance * 1000 + left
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
