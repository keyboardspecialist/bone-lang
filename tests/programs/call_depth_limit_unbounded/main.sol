module programs.call_depth_limit_unbounded

function forever(mode: Int64) -> Int64 effects { diverge } {
    if mode == 0 { return forever(mode) } else { return ping(mode) }
}

function ping(mode: Int64) -> Int64 effects { diverge } {
    return pong(mode)
}

function pong(mode: Int64) -> Int64 effects { diverge } {
    return ping(mode)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { diverge } {
    return forever(a) + b
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console>, diverge } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
