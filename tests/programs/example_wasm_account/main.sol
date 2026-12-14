module example.account_credit

/// The value main prints.
public function launch(balance: Int64, credit: Int64) -> Int64 effects { pure }
    ensures { result >= old(balance) } {
    return balance + credit
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, balance: Int64, credit: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(balance, credit)) + "\n")
    return 0
}
