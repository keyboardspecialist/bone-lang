module shrink.main

/// The fee on an amount, with a surcharge from 2_500 on.
public function fee(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1_000_000 }
{
    if amount >= 2_500 {
        return amount / 10 + 1
    }
    return amount / 10
}
