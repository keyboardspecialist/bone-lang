module programs.value_semantics_moves.moved_in_loop

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

@entry
public function launch(value: Int64) -> Int64 effects { diverge } {
    let callback = double
    var total = value
    var rounds = 0
    while rounds < 2 {
        total = callback(total)
        rounds += 1
    }
    return total
}
