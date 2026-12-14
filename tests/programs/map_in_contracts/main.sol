module programs.map_in_contracts

// Moves amount from one account to another; the total stays the same.
function transfer(accounts: inout Map<Text, Int64>, from: Text, to: Text, amount: Int64) -> ()
effects { pure }
requires {
    amount > 0
    get(accounts, from) != Option.none
    get(accounts, to) != Option.none
    accounts[from] >= amount
}
ensures {
    keys(accounts) == keys(old(accounts))
    sum (_, balance) in accounts { balance } == sum (_, balance) in old(accounts) { balance }
    accounts[from] == old(accounts)[from] - amount
}
{
    accounts[from] -= amount
    accounts[to] += amount
}

// A deliberately wrong version: with from == to it creates money.
function leaky_transfer(accounts: inout Map<Text, Int64>, from: Text, to: Text, amount: Int64) -> ()
effects { pure }
ensures { sum (_, balance) in accounts { balance } == sum (_, balance) in old(accounts) { balance } }
{
    let before = accounts[to]
    accounts[from] -= amount
    accounts[to] = before + amount
}

function opened(accounts: Map<Text, Int64>, name: Text) -> Map<Text, Int64>
effects { pure }
requires { get(accounts, name) == Option.none }
ensures {
    length(result) == length(accounts) + 1
    result[name] == 0
    all (key, balance) in accounts { result[key] == balance }
}
{
    var out = accounts
    out[name] = 0
    return out
}

/// The value main prints.
public function launch(scenario: Int64, amount: Int64) -> Int64 effects { pure } {
    var accounts = ["ann": 100, "bob": 50]
    accounts = opened(accounts, "cy")
    if scenario == 0 {
        transfer(accounts, "ann", "cy", amount)
        return accounts["ann"] * 1000 + accounts["cy"]
    }
    if scenario == 1 {
        transfer(accounts, "ann", "dan", amount)
        return 0
    }
    if scenario == 2 {
        leaky_transfer(accounts, "bob", "cy", amount)
        leaky_transfer(accounts, "bob", "bob", amount)
        return accounts["bob"]
    }
    accounts = opened(accounts, "bob")
    return length(accounts)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, amount)) + "\n")
    return 0
}
