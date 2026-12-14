module programs.record_assignment

record Counter {
    count: Int64,
    step: Int64,
}

record Board {
    left: Counter,
    right: Counter,
    turns: Int64,
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var board = Board {
        left = Counter { count = 0, step = a },
        right = Counter { count = 100, step = b },
        turns = 0,
    }
    let before = board
    board.left.count = board.left.count + board.left.step
    board.right.count -= board.right.step
    board.turns += 1
    board.left = Counter { count = board.left.count * 2, step = 0 }
    if before.left.count != 0 || before.turns != 0 { return 0 - 1 }
    return board.left.count * 10000 + board.right.count * 10 + board.turns
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
