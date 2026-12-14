module programs.record_update_try

public enum BankError {
    overdrawn(short: Int64),
}

public enum LoadError {
    missing(id: Int64),
}

public record Ledger {
    id: Int64,
    balance: Int64,
}

/// An account never holds a negative balance; `try` on an update that would
/// make one fails with the error the type names.
public type Account = refined Ledger where self.balance >= 0 fails BankError.overdrawn(0 - self.balance)

public function withdraw(account: Account, amount: Int64) -> Account
effects { fails<BankError> } {
    return try account with { balance = account.value.balance - amount }
}

/// No effects clause: fails<BankError> is inferred from the try.
function deposit(account: Account, amount: Int64) -> Account {
    return try account with { balance = account.value.balance + amount }
}

function load(id: Int64) -> Account effects { fails<LoadError> } {
    if id < 0 { fail LoadError.missing(id) }
    return Account(Ledger { id = id, balance = 10 })
}

/// The `try` before the update covers the update; `load` has its own.
function load_and_withdraw(id: Int64, amount: Int64) -> Account
effects { fails<LoadError>, fails<BankError> } {
    return try (try load(id)) with { balance = 10 - amount }
}

/// The caller recovers from a failed withdrawal.
function attempt(account: Account, amount: Int64) -> Text effects { pure } {
    return try withdraw(account, amount) recover {
        left: Account => "left " + to_text(left.value.balance)
        overdrawn(short) => "overdrawn by " + to_text(short)
    }
}

/// The update's own failure is recovered where it happens.
function clamped(account: Account, amount: Int64) -> Int64 effects { pure } {
    let left = try account with { balance = account.value.balance - amount } recover {
        overdrawn(_) => account with { balance = 0 }
    }
    return left.value.balance
}

/// The lines main prints for one scenario.
public function launch(scenario: Int64, amount: Int64) -> Text
effects { fails<BankError>, fails<LoadError> } {
    let account = Account(Ledger { id = 1, balance = 10 })
    if scenario == 0 {
        return to_text((try withdraw(account, amount)).value.balance) + "\n"
    }
    if scenario == 1 {
        return attempt(account, amount) + "\n"
    }
    if scenario == 2 {
        return to_text(clamped(account, amount)) + "\n"
    }
    if scenario == 3 {
        return to_text((try deposit(account, 0 - amount)).value.balance) + "\n"
    }
    if scenario == 4 {
        return to_text((try load_and_withdraw(amount, amount)).value.balance) + "\n"
    }
    // Without `try` the same violation is a defect.
    return to_text((account with { balance = account.value.balance - amount }).value.balance) + "\n"
}

@entry
public function main(console: capability Console, scenario: Int64, amount: Int64) -> Int64
effects { console.write<console>, fails<BankError>, fails<LoadError> } {
    console.write(try launch(scenario, amount))
    return 0
}
