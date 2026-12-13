module programs.control_diverge_loops

function collatz_steps(start: Int64) -> Int64 effects { diverge } {
    var value = start
    var steps = 0
    while value != 1 {
        if value % 2 == 0 {
            value = value / 2
        } else {
            value = value * 3 + 1
        }
        steps += 1
    }
    return steps
}

@entry
public function launch() -> Int64 effects { diverge } {
    var total = 0
    var start = 1
    loop {
        if start > 6 {
            break
        }
        total += collatz_steps(start)
        start += 1
    }
    return total
}
