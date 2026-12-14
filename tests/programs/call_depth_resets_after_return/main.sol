module programs.call_depth_resets_after_return

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 } else { return 1 + descend(remaining - 1) }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = 0
    var round = 0
    while round < b decreases { b - round } {
        total += descend(a)
        round += 1
    }
    return total
}
