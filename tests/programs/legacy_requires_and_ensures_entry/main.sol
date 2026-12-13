module programs.legacy_requires_and_ensures_entry

@entry
public function launch() -> Int64 effects { pure }
requires { true }
ensures { result == 42 } {
    return 42
}
