module programs.legacy_panic_in_callee

private function inner() -> Int64 effects { panic } {
    panic "nested panic"
}

@entry
public function launch() -> Int64 effects { panic } {
    return inner()
}
