module programs.call_depth_limit_unbounded

function forever(mode: Int64) -> Int64 effects { pure } {
    if mode == 0 { return forever(mode) } else { return ping(mode) }
}

function ping(mode: Int64) -> Int64 effects { pure } {
    return pong(mode)
}

function pong(mode: Int64) -> Int64 effects { pure } {
    return ping(mode)
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return forever(a) + b
}
