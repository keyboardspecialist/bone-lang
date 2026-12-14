module coin

/// An amount of money in cents.
public record Money {
    cents: Int64,
}

public function add(left: Money, right: Money) -> Money effects { pure } {
    return Money { cents = left.cents + right.cents }
}

public trait Describe {
    function describe(self: Self) -> Text effects { pure }
}

implementation Describe for Money {
    function describe(self: Self) -> Text effects { pure } {
        return to_text(self.cents) + " cents"
    }
}

/// A dependency's tests are not run by the package that depends on it.
test "a dependency's test" 1 == 2

@stable("coin.label")
public function label() -> Text effects { pure } {
    return "money"
}
