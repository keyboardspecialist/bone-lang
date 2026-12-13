module programs.legacy_require_else_panic.satisfied

@entry
public function launch() -> Int64 effects { panic } {
    require true else { panic "not reached" }
    return 42
}
