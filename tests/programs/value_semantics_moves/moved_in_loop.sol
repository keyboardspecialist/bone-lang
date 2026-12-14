module programs.value_semantics_moves.moved_in_loop

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

function increment(value: Int64) -> Int64 effects { pure } {
    return value + 1
}

// A plain function value is called and reassigned on every iteration.
/// The value main prints.
public function launch(value: Int64) -> Int64 effects { pure } {
    var callback: function(Int64) -> Int64 effects { pure } = double
    var total = value
    var rounds = 0
    while rounds < 4 decreases { 4 - rounds } {
        total = callback(total)
        if callback(10) == 20 { callback = increment } else { callback = double }
        rounds += 1
    }
    return total
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(value)) + "\n")
    return 0
}
