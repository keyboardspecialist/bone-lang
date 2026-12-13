module programs.legacy_ensures_callee_unreachable

function refuse() -> Int64 effects { pure } {
    unreachable
}

@entry
public function launch() -> Int64 effects { pure } ensures { false } {
    return refuse()
}
