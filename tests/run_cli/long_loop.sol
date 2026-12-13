module run.long_loop

@entry
public function launch() -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < 20_000 decreases { 20_000 - index } {
        total += index % 7
        index += 1
    }
    return total - 59_997
}
