module programs.match_as_statement_with_control_flow

enum Step {
    add(amount: Int64),
    skip,
    stop,
}

function step(index: Int64, limit: Int64) -> Step effects { pure } {
    if index >= limit { return Step.stop }
    if index % 3 == 0 { return Step.skip }
    return Step.add(index)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    loop decreases { a - index } {
        let current = step(index, a)
        index += 1
        match current {
            add(amount) => {
                total += amount
            }
            skip => {
                continue
            }
            stop => {
                break
            }
        }
        if total > b { return 0 - total }
    }
    return total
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
