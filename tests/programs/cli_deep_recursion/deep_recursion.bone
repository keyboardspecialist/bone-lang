module run.deep_recursion

function depth(remaining: Int64) -> Int64 effects { diverge } {
    return if remaining == 0 { 0 } else { 1 + depth(remaining - 1) }
}

@entry
public function launch() -> Int64 effects { diverge } {
    return depth(5_000) - 5_000
}

test "five thousand frames" depth(5_000) == 5_000
