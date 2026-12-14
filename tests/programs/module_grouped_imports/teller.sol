module programs.grouped.bank.teller

use programs.grouped.bank.account.{Account, State, can_withdraw, withdraw}

public function pay_out(account: Account, amount: Int64) -> Account effects { pure } {
    if can_withdraw(account, amount) {
        return withdraw(account, amount)
    }
    return account
}

public function opened(balance: Int64) -> Account effects { pure } {
    return Account { balance = balance, state = State.open }
}

public function frozen(balance: Int64) -> Account effects { pure } {
    return Account { balance = balance, state = State.frozen }
}
