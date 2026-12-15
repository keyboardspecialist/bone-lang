module measure.main

/// The sum of 1 to n.
public function sum_to(n: Int64) -> Int64
effects { pure }
requires { n >= 0 }
decreases { n + 1 }
{
    if n == 0 { return 0 }
    return n + sum_to(n - 1)
}
