module programs.inout_in_loop

function advance(position: inout Int64, velocity: inout Int64) -> () effects { pure } {
    position += velocity
    velocity -= 1
}

@entry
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
