module generated.main

/// A name of 1 to 12 characters.
public type Name = refined Text where length(self) >= 1 && length(self) <= 12

/// Claims a result below 12, which a name of exactly 12 characters breaks:
/// only the boundary of the refinement shows it.
public function badge_width(name: Name) -> Int64
effects { pure }
ensures { result < 12 }
{
    return length(name.value)
}

/// Breaks its postcondition from 500 on; the input shown is the smallest.
public function doubled(x: Int64) -> Int64
effects { pure }
requires { x >= 0 }
ensures { result < 1000 }
{
    return x * 2
}
