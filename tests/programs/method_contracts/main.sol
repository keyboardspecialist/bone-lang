module programs.method_contracts

enum Problem {
    negative,
    too_large,
}

trait Priced {
    function price(self: Self, quantity: Int64) -> Int64 effects { fails<Problem> }
}

// A method with every kind of clause a function takes.
record Item {
    cents: Int64,
    limit: Int64,
}

implementation Priced for Item {
    function price(self: Self, quantity: Int64) -> Int64 effects { fails<Problem> }
    requires { self.cents >= 0 }
    ensures { result == self.cents * old(quantity) }
    fails {
        Problem.negative when quantity < 0
        too_large
    }
    {
        if quantity > self.limit { fail Problem.too_large }
        return self.cents * quantity
    }
}

// Its body does not keep its postcondition.
record Discounted {
    cents: Int64,
}

implementation Priced for Discounted {
    function price(self: Self, quantity: Int64) -> Int64 effects { fails<Problem> }
    ensures { result <= self.cents * quantity }
    {
        return self.cents * quantity + 1
    }
}

// A generic call reaches whichever implementation the type has.
function total<T: Priced>(item: T, quantity: Int64) -> Int64 effects { fails<Problem> } {
    return try item.price(quantity)
}

trait Counter {
    function count(self: Self, n: Int64) -> Int64 effects { pure }
}

// A recursive method states a measure.
record Steps {
    size: Int64,
}

implementation Counter for Steps {
    function count(self: Self, n: Int64) -> Int64 effects { pure }
    decreases { n }
    {
        if n <= 0 { return 0 }
        return self.size + self.count(n - 1)
    }
}

// Its measure does not get smaller.
record Stall {
    size: Int64,
}

implementation Counter for Stall {
    function count(self: Self, n: Int64) -> Int64 effects { pure }
    decreases { n }
    {
        if n <= 0 { return 0 }
        return self.count(n)
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function priced(mode: Int64, n: Int64) -> Int64 effects { pure } {
    let outcome = if mode == 1 {
        try total(Item { cents = 3, limit = 10 }, n) recover {
            negative => 0 - 1
            too_large => 0 - 2
        }
    } else if mode == 2 {
        try total(Item { cents = 0 - 3, limit = 10 }, n) recover {
            negative => 0 - 1
            too_large => 0 - 2
        }
    } else {
        try total(Discounted { cents = 3 }, n) recover {
            negative => 0 - 1
            too_large => 0 - 2
        }
    }
    return outcome
}

@entry
public function main(console: capability Console, mode: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    if mode == 4 {
        console.write(to_text(Steps { size = 2 }.count(n)) + "\n")
    } else if mode == 5 {
        console.write(to_text(Stall { size = 2 }.count(n)) + "\n")
    } else {
        console.write(to_text(priced(mode, n)) + "\n")
    }
    return 0
}
