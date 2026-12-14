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

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { diverge } {
    return forever(a) + b
}
