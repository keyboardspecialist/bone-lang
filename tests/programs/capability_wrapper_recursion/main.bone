module programs.capability_wrapper_recursion

/// An interface.
capability Depth {
    function depth() -> Int64 effects { pure }
}

capability Ground: Depth {
    function depth() -> Int64 effects { pure } { return 0 }
}

/// Calls the same operation on its source, through the interface. That call
/// may reach Layer.depth again, but on the wrapped value, which is strictly
/// inner: it needs no `decreases`.
capability Layer: Depth from below: capability Depth {
    function depth() -> Int64 effects { pure } { return below.depth() + 1 }
}

/// A Console over a Console: each write goes through every layer beneath it.
capability Prefixed: Console from sink: capability Console {
    function write(value: Text) -> () effects { console.write<Self> } {
        sink.write("> ")
        sink.write(value)
    }
}

/// A cycle through dispatch that is not on a wrapped value: the operations of
/// Step and count call each other, so each needs a measure.
capability Step {
    function step(n: Int64) -> Int64 effects { pure }
}

capability Countdown: Step {
    function step(n: Int64) -> Int64 effects { pure } decreases { 2 * n } {
        if n <= 0 { return 0 }
        let next = Countdown {}
        return count(next, n - 1)
    }
}

/// Calls back with the same `n`: the measure of count does not get smaller.
capability Stuck: Step {
    function step(n: Int64) -> Int64 effects { pure } decreases { 2 * n } {
        let same = Stuck {}
        return count(same, n)
    }
}

function count(stepper: borrow capability Step, n: Int64) -> Int64 effects { pure }
decreases { 2 * n + 1 } {
    return stepper.step(n) + 1
}

function measure(value: borrow capability Depth) -> Int64 effects { pure } {
    return value.depth()
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> Int64
effects { console.write<console> } {
    let ground = Ground {}
    let one = Layer { below = ground }
    let two = Layer { below = one }
    let three = Layer { below = two }
    let once = Prefixed { sink = console }
    let twice = Prefixed { sink = once }
    twice.write("nested\n")
    if length(arguments) == 1 {
        let stuck = Stuck {}
        return count(stuck, 2)
    }
    let countdown = Countdown {}
    return measure(three) + count(countdown, 4)
}
