module programs.capability_failure_after_output

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function risky(console: borrow capability Console, divisor: Int64) -> Int64
effects { console.write<console> } {
    console.write("before\n")
    let value = 100 / divisor
    console.write("after\n")
    return value
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console>, panic } {
    let first = risky(console, 5)
    if first == 20 {
        console.write("first ok\n")
    }
    let second = risky(console, 0)
    panic "not reached"
}
