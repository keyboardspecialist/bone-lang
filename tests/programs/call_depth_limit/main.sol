module programs.call_depth_limit

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 } else { return 1 + descend(remaining - 1) }
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return descend(a) + b
}
