module programs.legacy_depth_self_recursion.depth_64

function descend(value: Int64) -> Int64 effects { pure } decreases { value } {
    if value == 0 { return 42 } else { return descend(value - 1) }
}

@entry
public function launch() -> Int64 effects { pure } { return descend(63) }
