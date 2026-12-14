module programs.grouped.bank.account

public enum State {
    open,
    frozen,
}

public record Account {
    balance: Int64,
    state: State,
}

public function can_withdraw(account: Account, amount: Int64) -> Bool effects { pure } {
    return account.state == State.open && amount <= account.balance
}

public function withdraw(account: Account, amount: Int64) -> Account effects { pure }
requires { can_withdraw(account, amount) }
{
    return Account { balance = account.balance - amount, state = account.state }
}
