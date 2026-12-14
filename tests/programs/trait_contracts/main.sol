module programs.trait_contracts

enum Problem {
    empty,
    too_large,
}

// Written before its trait: the trait's clauses are still checked first.
// It names its parameter `wanted` and adds an ensures; its body keeps
// neither.
record Broken {
    items: Int64,
}

implementation Stock for Broken {
    function count(self: Self) -> Int64 effects { pure } {
        return self.items
    }

    function take(self: Self, wanted: Int64) -> Int64 effects { fails<Problem> }
    ensures { result == 0 }
    {
        return self.items
    }
}

// The trait's clauses bind every implementation. They call another method
// of the trait on `self`.
trait Stock {
    function count(self: Self) -> Int64 effects { pure }
    ensures { result >= 0 }

    function take(self: Self, amount: Int64) -> Int64 effects { fails<Problem> }
    requires { amount > 0 }
    ensures { result == self.count() - amount }
    fails {
        Problem.empty when self.count() == 0
        too_large
    }
}

// Keeps every clause, names its parameter `n` and adds an ensures.
record Shelf {
    items: Int64,
}

implementation Stock for Shelf {
    function count(self: Self) -> Int64 effects { pure } {
        return self.items
    }

    function take(self: Self, n: Int64) -> Int64 effects { fails<Problem> }
    ensures { result >= 0 }
    {
        if n > self.items { fail Problem.too_large }
        return self.items - n
    }
}

// Keeps the trait's ensures on `take` but not its own, and fails with an
// error the trait's fails clause does not allow.
record Leaky {
    items: Int64,
}

implementation Stock for Leaky {
    function count(self: Self) -> Int64 effects { pure } {
        return self.items
    }

    function take(self: Self, amount: Int64) -> Int64 effects { fails<Problem> }
    ensures { result >= 0 }
    {
        if amount > 100 { fail Problem.empty }
        return self.items - amount
    }
}

// A generic call reaches whichever implementation the type has.
function settle<T: Stock>(stock: T, amount: Int64) -> Int64 effects { pure } {
    return try stock.take(amount) recover {
        empty => 0 - 1
        too_large => 0 - 2
    }
}

function run(mode: Int64, items: Int64, amount: Int64) -> Int64 effects { pure } {
    if mode == 1 { return settle(Shelf { items = items }, amount) }
    if mode == 2 { return settle(Broken { items = items }, amount) }
    if mode == 3 { return Leaky { items = items }.count() }
    return try Leaky { items = items }.take(amount) recover {
        empty => 0 - 1
        too_large => 0 - 2
    }
}

@entry
public function main(console: capability Console, mode: Int64, items: Int64, amount: Int64)
-> Int64
effects { console.write<console> } {
    console.write(to_text(run(mode, items, amount)) + "\n")
    return 0
}
