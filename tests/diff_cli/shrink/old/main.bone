module shrink.main

/// The fee on an amount.
public function fee(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1_000_000 }
{
    return amount / 10
}
