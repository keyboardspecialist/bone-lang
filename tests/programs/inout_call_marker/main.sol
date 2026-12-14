module programs.inout_call_marker

record Account {
    balance: Int64,
}

enum AccountError {
    short(missing: Int64),
}

trait Ledger {
    function take(self: inout Self, amount: Int64) -> Int64 effects { fails<AccountError> }
    function shown(self: borrow Self) -> Text effects { pure }
}

implementation Ledger for Account {
    function take(self: inout Self, amount: Int64) -> Int64 effects { fails<AccountError> }
    fails {
        AccountError.short(amount - self.balance) when self.balance < amount
    }
    {
        self.balance -= amount
        return self.balance
    }

    function shown(self: borrow Self) -> Text effects { pure } {
        return to_text(self.balance)
    }
}

capability Bank {
    function deposit(account: inout Account, amount: Int64) -> () effects { pure } {
        account.balance += amount
    }
}

function withdraw(account: inout Account, amount: Int64) -> () effects { pure } {
    account.balance -= amount
}

function twice(change: function(inout Account, Int64) -> () effects { pure }, account: inout Account) -> () effects { pure } {
    change(inout account, 1)
    change(inout account, 1)
}

/// Every call that changes `account` says so where it is written.
public function launch(bank: capability Bank, amount: Int64) -> Text effects { pure } {
    var account = Account { balance = 100 }
    withdraw(inout account, 10)
    withdraw(account = inout account, amount = 5)
    twice(withdraw, inout account)
    bank.deposit(inout account, 7)
    let left = try inout account.take(amount) recover {
        short(missing) => 0 - missing
    }
    return account.shown() + " " + to_text(left)
}

@entry
public function main(console: capability Console, bank: capability Bank, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(launch(bank, amount) + "\n")
    return 0
}
