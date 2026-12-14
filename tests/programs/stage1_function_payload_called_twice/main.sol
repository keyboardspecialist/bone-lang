module programs.stage1_function_payload_called_twice

// A function-typed enum payload is bound in a match arm and can be called
// more than once there.

enum Step {
    none,
    apply(operation: function(Int64) -> Int64 effects { pure }),
}

function triple(x: Int64) -> Int64 effects { pure } { return x * 3 }

function decrement(x: Int64) -> Int64 effects { pure } { return x - 1 }

function run_twice(step: Step, value: Int64) -> Int64 effects { pure } {
    return match step {
        apply(operation) => operation(operation(value))
        none => value
    }
}

/// The value main prints.
public function launch(which: Int64, value: Int64) -> Int64 effects { pure } {
    let step = if which == 0 {
        Step.none
    } else if which == 1 {
        Step.apply(triple)
    } else {
        Step.apply(decrement)
    }
    let twice = run_twice(step, value)
    match step {
        apply(operation) => {
            let once = operation(value)
            return twice * 1000 + once + operation(once) - operation(once)
        }
        none => { return twice }
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, value)) + "\n")
    return 0
}
