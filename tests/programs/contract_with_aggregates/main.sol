module programs.contract_with_aggregates

record Account {
    owner: Text,
    balance: Int64,
}

function deposit(account: Account, amount: Int64) -> Account effects { pure }
requires { amount > 0 && account.owner != "" }
ensures {
    result.owner == account.owner
    result.balance == old(account.balance) + amount
    result != old(account)
}
{
    return Account { owner = account.owner, balance = account.balance + amount }
}

function rename(account: inout Account, owner: Text) -> () effects { pure }
ensures { account.owner == owner && account.balance == old(account).balance }
{
    account.owner = owner
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var account = Account { owner = if a > 0 { "ada" } else { "" }, balance = a }
    account = deposit(account, b)
    rename(account, "grace")
    if account.owner == "grace" { return account.balance }
    return 0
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
