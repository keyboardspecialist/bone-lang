module programs.legacy_call_self_recursion_depth_limit

function recur() -> Int64 effects { diverge } {
    return recur()
}

@entry
public function launch() -> Int64 effects { diverge } {
    return recur()
}
