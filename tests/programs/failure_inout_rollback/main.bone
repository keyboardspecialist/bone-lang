module programs.failure_inout_rollback

enum AccountError {
    overdrawn(short: Int64),
}

record Account {
    balance: Int64,
    withdrawals: Int64,
}

record Bank {
    checking: Account,
    savings: Account,
}

trait Spend {
    function spend(self: inout Self, amount: Int64) -> Int64 effects { fails<AccountError> }
}

implementation Spend for Account {
    function spend(self: inout Self, amount: Int64) -> Int64 effects { fails<AccountError> } {
        self.withdrawals += 1
        self.balance -= amount
        if self.balance < 0 { fail AccountError.overdrawn(0 - self.balance) }
        return self.balance
    }
}

function withdraw(balance: inout Int64, amount: Int64) -> Int64 effects { fails<AccountError> } {
    balance -= amount
    if balance < 0 { fail AccountError.overdrawn(0 - balance) }
    return balance
}

function withdraw_from(account: inout Account, amount: Int64) -> Int64
effects { fails<AccountError> } {
    account.withdrawals += 1
    return try withdraw(inout account.balance, amount)
}

function spend_twice<T: Spend>(value: inout T, amount: Int64) -> Int64
effects { fails<AccountError> } {
    try inout value.spend(amount)
    return try inout value.spend(amount)
}

function transfer(bank: inout Bank, amount: Int64) -> Int64 effects { fails<AccountError> } {
    try withdraw_from(inout bank.checking, amount)
    bank.savings.balance += amount
    let fee = try withdraw_from(inout bank.savings, amount * 2)
    return fee
}

function state(account: Account) -> Int64 effects { pure } {
    return account.withdrawals * 1000 + account.balance
}

/// The value main prints.
public function launch(mode: Int64, amount: Int64) -> Int64 effects { pure } {
    var account = Account { balance = 100, withdrawals = 0 }
    if mode == 1 {
        var cash = 100
        try withdraw(inout cash, amount) recover { overdrawn(short) => { return 0 - cash } }
        return cash
    }
    if mode == 2 {
        try withdraw(inout account.balance, amount) recover {
            overdrawn(short) => { return 0 - account.balance }
        }
        return account.balance
    }
    if mode == 3 {
        try withdraw_from(inout account, amount) recover {
            overdrawn(short) => { return 0 - state(account) }
        }
        return state(account)
    }
    if mode == 4 {
        try inout account.spend(amount) recover { overdrawn(short) => { return 0 - state(account) } }
        return state(account)
    }
    if mode == 5 {
        try spend_twice(inout account, amount) recover {
            overdrawn(short) => { return 0 - state(account) }
        }
        return state(account)
    }
    if mode == 7 {
        let take = withdraw
        var cash = 100
        try take(inout cash, amount) recover { overdrawn(short) => { return 0 - cash } }
        return cash
    }
    var bank = Bank { checking = account, savings = Account { balance = 10, withdrawals = 0 } }
    try transfer(inout bank, amount) recover {
        overdrawn(short) => { return 0 - state(bank.checking) * 1000000 - state(bank.savings) }
    }
    return state(bank.checking) * 1000000 + state(bank.savings)
}

@entry
public function main(console: capability Console, mode: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(mode, amount)) + "\n")
    return 0
}
