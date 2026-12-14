module contracts.orders

// An ordinary comment is not part of the view.
/// A positive count of items, at most one thousand.
public type Count = refined Int64 where self > 0 && self <= 1000

/// Identifies an order; reached only through Line.
type OrderId = distinct Int64

/* A block comment is dropped too. */
record Line {
    /// The order this line belongs to.
    order: OrderId,
    quantity: Int64, // a trailing comment is dropped
    price_cents: Int64,
}

record Scratch {
    value: Int64,
}

enum Unused {
    first,
    second,
}

public enum Status {
    pending,
    settled,
}

public trait Priced {
    function price(self: Self) -> Int64 effects { pure }
}

implementation Priced for Line {
    function price(self: Self) -> Int64 effects { pure } {
        // A comment inside a body disappears with the body.
        return self.quantity * self.price_cents
    }
}

implementation Priced for Scratch {
    function price(self: Self) -> Int64 effects { pure } {
        return self.value
    }
}

public function total<T: Priced>(item: T) -> Int64 effects { pure } {
    return item.price()
}

/// Price of one line after a discount.
@stable("contracts.line_total.v1")
public function line_total(
    line: Line,
    discount_cents: Int64,
) -> Int64
effects { pure }
requires {
    line.quantity > 0
    line.price_cents >= 0
    discount_cents >= 0
}
ensures {
    result >= 0
    result <= line.quantity * line.price_cents
}
{
    let gross = line.quantity * line.price_cents
    if discount_cents > gross {
        return 0
    } else {
        return gross - discount_cents
    }
}

/// Moves a pending order on; any other status is a caller's error.
public function settle(status: Status) -> Status
effects { pure }
requires { status is pending }
{
    return Status.settled
}

function scratch_value(scratch: Scratch) -> Int64 effects { pure } {
    return scratch.value
}

test "discount never makes a total negative" line_total(Line {
        order = OrderId(1),
        quantity = 2,
        price_cents = 300,
    }, 900) == 0
