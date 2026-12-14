module programs.match_record_patterns

record Account {
    balance: Int64,
    frozen: Bool,
    owner: (Int64, Bool),
}

function spendable(account: Account) -> Int64 effects { pure } {
    return match account {
        Account { frozen = true } => 0
        Account { balance = balance, owner = (_, true) } => balance
        Account { balance = balance, owner = (id, false) } => balance / 2 + id
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return spendable(Account { balance = a, frozen = b < 0, owner = (7, b > 0) })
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
