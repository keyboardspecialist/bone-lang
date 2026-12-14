module programs.refined_fails_recover

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

// The error may read self.
type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Small = refined Int64 where self <= 1000 fails MoneyError.too_large(self)
// No fails: a failed predicate is always a defect.
type Even = refined Int64 where self % 2 == 0

function checked(amount: Int64) -> Int64 effects { pure } {
    let cents = try Cents(amount) recover {
        negative => Cents(0)
        too_large(limit) => Cents(limit)
    }
    return cents.value
}

function capped(amount: Int64) -> Int64 effects { pure } {
    return try Small(amount) recover {
        small: Small => small.value
        too_large(amount) => 0 - amount
        negative => 0 - 1
    }
}

function accepted(amount: Int64) -> Bool effects { pure } {
    return try Cents(amount) recover {
        Cents => true
        MoneyError => false
    }
}

/// The value main prints.
public function launch(selector: Int64, amount: Int64) -> Int64 effects { pure } {
    if selector == 0 { return checked(amount) }
    if selector == 1 { return capped(amount) }
    if selector == 2 {
        if accepted(amount) { return 1 }
        return 0
    }
    // Without try the same failure is a defect, not an error.
    if selector == 3 { return Cents(amount).value }
    return Even(amount).value
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64, amount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector, amount)) + "\n")
    return 0
}
