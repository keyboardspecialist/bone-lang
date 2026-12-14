module behavior.rules

public type Percent = refined Int64 where self >= 0 && self <= 100

public enum ParseError {
    empty,
    not_a_number(text: Text),
}

public record Shelf {
    stock: Map<Text, Int64>,
    taken: Int64,
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

/// The comparison moves from `>` to `>=`: 40 changes sides.
public function overtime(hours: Int64) -> Int64 effects { pure } {
    if hours >= 40 {
        return hours
    }
    return 0
}

/// Its text is the same in both versions; what it calls is not.
public function overtime_pay(hours: Int64, rate: Int64) -> Int64 effects { pure } {
    return overtime(hours) * rate
}

/// Rewritten without a change in what it returns.
public function total(values: List<Int64>) -> Int64 effects { pure } {
    return sum value in values { value }
}

/// Rewritten, and the same wherever its precondition holds.
public function half(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 }
{
    return (amount - amount % 2) / 2
}

/// No generated input satisfies the precondition.
public function particular(a: Int64, b: Int64) -> Int64
effects { pure }
requires { a > 5000000 && a < 5000010 && b == a + 77777 }
{
    return b + a + 0
}

/// A function without parameters whose value changes.
public function limit() -> Int64 effects { pure } {
    return 12
}

/// The value left in an `inout` argument changes.
public function take(shelf: inout Shelf, sku: Text) -> Int64
effects { pure }
{
    let left = match get(shelf.stock, sku) {
        some(count) => count
        none => 0
    }
    if left > 0 {
        shelf.stock[sku] = left - 1
        shelf.taken += left
    }
    return left
}

/// The error an empty text fails with changes.
public function parse(text: Text) -> Int64
effects { fails<ParseError> }
fails {
    not_a_number(_)
    empty
}
{
    if text == "" {
        fail ParseError.empty
    }
    return match to_int(text) {
        some(number) => number
        none => {
            fail ParseError.not_a_number(text)
        }
    }
}

/// Takes a refined type: every input satisfies its predicate.
public function scale(share: Percent, amount: Int64) -> Int64 effects { pure } {
    return amount / 100 * share.value
}

/// Needs a capability, so it cannot be run on generated inputs.
public function announce(console: capability Console, hours: Int64) -> ()
effects { console.write<console> }
{
    console.write(to_text(overtime(hours)) + "\n")
}

/// Its parameters change, so the versions take different inputs.
public function widened(amount: Int64, extra: Int64) -> Int64 effects { pure } {
    return amount + extra
}

/// Rewritten; its postcondition holds before and after.
public function clamp(amount: Int64) -> Int64
effects { pure }
ensures { result >= 0 && result <= 100 }
{
    var kept = amount
    if kept < 0 {
        kept = 0
    }
    if kept > 100 {
        kept = 100
    }
    return kept
}

/// The new body breaks the postcondition.
public function discount(price: Int64) -> Int64
effects { pure }
requires { price >= 0 && price <= 1000000 }
ensures { result <= price }
{
    return price + price / 10
}

/// Its text is the same in both versions; `discount`, which it calls, is not.
public function checkout(price: Int64) -> Int64
effects { pure }
requires { price >= 0 && price <= 1000000 }
{
    return discount(price) + 1
}

/// Both versions satisfy the postcondition and return different values.
public function rounded(amount: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1000000 }
ensures { result >= 0 }
{
    return (amount + 5) / 10 * 10
}

/// The postcondition does not hold when part exceeds whole, in either version.
public function ratio(part: Int64, whole: Int64) -> Int64
effects { pure }
requires { part >= 0 && part <= 1000000 && whole > 0 }
ensures { result <= 100 }
{
    return 100 * part / whole
}

/// New, with a postcondition its body keeps.
public function bonus(hours: Int64) -> Int64
effects { pure }
requires { hours >= 0 && hours <= 1000 }
ensures { result >= hours }
{
    return hours + hours / 4
}

/// New, with a postcondition its body does not keep.
public function penalty(hours: Int64) -> Int64
effects { pure }
requires { hours >= 0 && hours <= 1000 }
ensures { result > hours }
{
    return hours + hours / 4
}
