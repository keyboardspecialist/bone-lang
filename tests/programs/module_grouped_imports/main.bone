module programs.grouped.main

use programs.grouped.bank.account.{Account}
use programs.grouped.bank.teller.{
    frozen,
    opened,
    pay_out,
}

function balance_after(account: Account, amount: Int64) -> Int64 effects { pure } {
    return pay_out(account, amount).balance
}

@entry
public function main(console: capability Console, balance: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(balance_after(opened(balance), amount)) + "\n")
    console.write(to_text(balance_after(frozen(balance), amount)) + "\n")
    return 0
}
