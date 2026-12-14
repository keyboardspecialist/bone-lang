module programs.inout_field_place

record Wallet {
    coins: Int64,
    notes: (Int64, Int64),
}

function take(amount: inout Int64, wanted: Int64) -> Int64 effects { pure } {
    if amount < wanted {
        let all = amount
        amount = 0
        return all
    }
    amount -= wanted
    return wanted
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var wallet = Wallet { coins = a, notes = (b, 100) }
    let before = wallet
    let coins = take(wallet.coins, 5)
    let notes = take(wallet.notes.0, 5)
    if before.coins != a { return 0 - 1 }
    return wallet.coins * 1000000 + wallet.notes.0 * 10000 + wallet.notes.1 * 100 + coins * 10 + notes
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
