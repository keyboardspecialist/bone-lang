module programs.inout_in_loop

function advance(position: inout Int64, velocity: inout Int64) -> () effects { pure } {
    position += velocity
    velocity -= 1
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var position = a
    var velocity = b
    var steps = 0
    while velocity > 0 decreases { velocity } {
        advance(position, velocity)
        steps += 1
    }
    return position * 100 + steps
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
