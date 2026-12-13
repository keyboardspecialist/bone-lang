module example.scalar_contract_balance

@entry
public function launch(balance: Int64, adjustment: Int64) -> Int64 effects { pure }
requires { adjustment != 0 && (balance >= 0 || adjustment > 0) }
ensures {
    if result == 0 { true } else { result >= old(balance) && !(result > 100) }
} {
    return balance + adjustment
}
