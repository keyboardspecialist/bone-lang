module programs.trait_inout_receiver

record Counter {
    count: Int64,
    step: Int64,
}

record Board {
    left: Counter,
    right: Counter,
}

trait Advance {
    function advance(self: inout Self) -> Int64 effects { pure }
    function reset(self: inout Self, step: Int64) -> () effects { panic }
}

implementation Advance for Counter {
    function advance(self: inout Self) -> Int64 effects { pure } {
        self.count += self.step
        return self.count
    }

    function reset(self: inout Self, step: Int64) -> () effects { panic } {
        if step <= 0 { panic "step must be positive" }
        self = Counter { count = 0, step = step }
    }
}

implementation Advance for Int64 {
    function advance(self: inout Self) -> Int64 effects { pure } {
        self += 1
        return self
    }

    function reset(self: inout Self, step: Int64) -> () effects { panic } {
        self = step
    }
}

function advance_twice<T: Advance>(value: inout T) -> Int64 effects { pure } {
    value.advance()
    return value.advance()
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    var board = Board { left = Counter { count = 0, step = a }, right = Counter { count = 10, step = 1 } }
    let first = board.left.advance()
    let second = advance_twice(board.left)
    board.right.reset(b)
    let third = board.right.advance()
    var plain = 40
    plain.advance()
    let fourth = advance_twice(plain)
    return board.left.count * 1000000 + first * 100000 + second * 1000 + third * 100 + fourth
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console>, panic } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
