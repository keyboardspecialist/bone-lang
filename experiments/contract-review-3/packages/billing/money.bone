module billing.money

/// An amount of money in cents, never negative. The upper bound (one
/// billion dollars) keeps every product of an amount and a rate well inside
/// Int64.
public type Cents = refined Int64 where self >= 0 && self <= 100_000_000_000

/// A rate in basis points: 100 is one percent, 10000 is the whole amount.
public type BasisPoints = refined Int64 where self >= 0 && self <= 10_000

/// How a division that does not come out even is rounded.
public enum Rounding {
    /// Halves go up: 2.5 becomes 3.
    half_up,
    /// Halves go to the even neighbor: 2.5 becomes 2, 3.5 becomes 4.
    half_even,
    /// Everything after the point is dropped.
    down,
}

/// The largest amount a Cents can hold.
public function max_cents() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 100_000_000_000
}

/// The largest total, and the largest sum of weights, that allocate accepts.
/// Their product stays inside Int64.
public function allocation_limit() -> Int64
effects { pure }
ensures { result > 0 && result * result <= 4_000_000_000_000_000_000 }
{
    return 2_000_000_000
}

/// The smaller of a and b.
public function min_of(a: Int64, b: Int64) -> Int64
effects { pure }
ensures {
    result <= a && result <= b
    result == a || result == b
}
{
    if a < b {
        return a
    }
    return b
}

/// The larger of a and b.
public function max_of(a: Int64, b: Int64) -> Int64
effects { pure }
ensures {
    result >= a && result >= b
    result == a || result == b
}
{
    if a > b {
        return a
    }
    return b
}

/// numerator divided by denominator, rounded as mode says.
public function divide(numerator: Int64, denominator: Int64, mode: Rounding) -> Int64
effects { pure }
requires {
    numerator >= 0 && numerator <= 4_000_000_000_000_000_000
    denominator > 0 && denominator <= 1_000_000_000_000_000_000
}
ensures {
    result >= 0
    result * denominator <= numerator + denominator
    result * denominator + denominator > numerator
}
{
    let quotient = numerator / denominator
    let twice_rest = (numerator % denominator) * 2
    return match mode {
        down => quotient
        half_up => if twice_rest >= denominator { quotient + 1 } else { quotient }
        half_even => {
            if twice_rest > denominator {
                return quotient + 1
            }
            if twice_rest == denominator && quotient % 2 == 1 {
                return quotient + 1
            }
            return quotient
        }
    }
}

/// rate of amount, rounded as mode says. Tax, discounts and fees are all
/// taken this way.
public function apply_rate(amount: Cents, rate: BasisPoints, mode: Rounding) -> Cents
effects { pure }
ensures { result.value <= amount.value }
{
    return Cents(divide(amount.value * rate.value, 10_000, mode))
}

/// total split in proportion to weights, by largest remainder: every part
/// first gets its share rounded down, then the cents left over go one each
/// to the parts with the largest remainders, the earlier part first on a
/// tie. A part with weight zero gets nothing.
public function allocate(total: Cents, weights: List<Int64>) -> List<Cents>
effects { pure }
requires {
    total.value <= allocation_limit()
    all weight in weights { weight >= 0 && weight <= allocation_limit() }
    sum weight in weights { weight } > 0
    sum weight in weights { weight } <= allocation_limit()
}
ensures {
    length(result) == length(weights)
    sum amount in result { amount.value } == total.value
    all i in 0 .. length(weights) { weights[i] > 0 || result[i].value == 0 }
}
{
    var whole = 0
    for weight in weights {
        whole += weight
    }
    var shares: List<Int64> = []
    var remainders: List<Int64> = []
    var given = 0
    for weight in weights {
        let share = total.value * weight / whole
        shares += [share]
        remainders += [total.value * weight % whole]
        given += share
    }
    var left = total.value - given
    while left > 0 decreases { left } {
        var best = -1
        for i in 0 .. length(weights) {
            if weights[i] > 0 && (best < 0 || remainders[i] > remainders[best]) {
                best = i
            }
        }
        shares[best] = shares[best] + 1
        remainders[best] = -1
        left -= 1
    }
    var amounts: List<Cents> = []
    for share in shares {
        amounts += [Cents(share)]
    }
    return amounts
}

/// digits with leading zeros to make width characters.
public function zero_pad(value: Int64, width: Int64) -> Text
effects { pure }
requires {
    value >= 0
    width >= 0 && width <= 20
}
ensures { length(result) >= width }
{
    var text = to_text(value)
    while length(text) < width decreases { width - length(text) } {
        text = "0" + text
    }
    return text
}

/// amount in dollars, with a comma between thousands and a leading `-`
/// when it is negative: `-1,234.05`.
public function format_cents(amount: Int64) -> Text
effects { pure }
{
    var dollars = amount / 100
    var cents = amount % 100
    if amount < 0 {
        dollars = -dollars
        cents = -cents
    }
    var grouped = ""
    while dollars >= 1_000 decreases { dollars } {
        grouped = "," + zero_pad(dollars % 1_000, 3) + grouped
        dollars = dollars / 1_000
    }
    grouped = to_text(dollars) + grouped
    let text = grouped + "." + zero_pad(cents, 2)
    if amount < 0 {
        return "-" + text
    }
    return text
}
