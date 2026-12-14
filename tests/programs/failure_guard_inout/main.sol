module programs.failure_guard_inout

enum AccountError {
    frozen,
    overdrawn(short: Int64),
}

record Account {
    balance: Int64,
    frozen: Bool,
}

// The guard reads the entry value of the inout argument.
function withdraw(balance: inout Int64, amount: Int64) -> Int64
effects { fails<AccountError> }
ensures { balance == old(balance) - amount }
fails { AccountError.overdrawn(amount - balance) when balance < amount }
{
    balance -= amount
    return balance
}

// A wrong ensures: violated whenever the body runs, never checked when a guard fails.
function withdraw_wrong_ensures(balance: inout Int64, amount: Int64) -> Int64
effects { fails<AccountError> }
ensures { balance == old(balance) }
fails { AccountError.overdrawn(amount - balance) when balance < amount }
{
    balance -= amount
    return balance
}

// Guards on fields of an inout record.
function withdraw_from(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> }
ensures { account.balance == old(account.balance) - amount }
fails {
    AccountError.frozen when account.frozen
    AccountError.overdrawn(amount - account.balance) when account.balance < amount
}
{
    account.balance -= amount
    return account.balance
}

// Takes a fee, then passes the account on: a guard failure of the inner call undoes the fee too.
function withdraw_with_fee(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> } {
    account.balance -= 1
    return try withdraw_from(account, amount)
}

// Failure: minus (1000 * short + balance after the call), or minus (500000 + balance) when frozen.
function report(error: AccountError, balance: Int64) -> Int64 effects { pure } {
    return match error {
        frozen => 0 - 500000 - balance
        overdrawn(short) => 0 - short * 1000 - balance
    }
}

function scalar(amount: Int64) -> Int64 effects { pure } {
    var cash = 100
    try withdraw(cash, amount) recover {
        error: AccountError => { return report(error, cash) }
    }
    return cash
}

function wrong_ensures(amount: Int64) -> Int64 effects { pure } {
    var cash = 100
    try withdraw_wrong_ensures(cash, amount) recover {
        error: AccountError => { return report(error, cash) }
    }
    return cash
}

function record_field(frozen: Bool, amount: Int64) -> Int64 effects { pure } {
    var account = Account { balance = 100, frozen = frozen }
    try withdraw_from(account, amount) recover {
        error: AccountError => { return report(error, account.balance) }
    }
    return account.balance
}

function nested(frozen: Bool, amount: Int64) -> Int64 effects { pure } {
    var account = Account { balance = 100, frozen = frozen }
    try withdraw_with_fee(account, amount) recover {
        error: AccountError => { return report(error, account.balance) }
    }
    return account.balance
}

// rule 1: Int64 inout; 2, 3: open and frozen record; 4, 5: open and frozen record through a wrapper;
// 6: Int64 inout with a wrong ensures
/// The value main prints.
public function launch(rule: Int64, amount: Int64) -> Int64 effects { pure } {
    if rule == 1 { return scalar(amount) }
    if rule == 2 { return record_field(false, amount) }
    if rule == 3 { return record_field(true, amount) }
    if rule == 4 { return nested(false, amount) }
    if rule == 6 { return wrong_ensures(amount) }
    return nested(true, amount)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, amount)) + "\n")
    return 0
}
