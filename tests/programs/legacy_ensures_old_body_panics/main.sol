module programs.legacy_ensures_old_body_panics

function refuse() -> Int64 effects { panic } {
    panic "old snapshot body panic"
}

function checked(value: Int64) -> Int64 effects { panic }
ensures { result == old(value) } {
    return refuse()
}

@entry
public function launch() -> Int64 effects { panic } {
    return checked(42)
}
