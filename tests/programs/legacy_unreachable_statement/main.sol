module programs.legacy_unreachable_statement

@entry
public function launch() -> Int64 effects { pure } {
    unreachable because { true }
}
