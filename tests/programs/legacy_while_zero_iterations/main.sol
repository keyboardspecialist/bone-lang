module programs.legacy_while_zero_iterations

@entry
public function launch() -> Int64 effects { pure } {
    var score = 31
    var running = false
    while running decreases { score } {
        running = false
    }
    return score
}
