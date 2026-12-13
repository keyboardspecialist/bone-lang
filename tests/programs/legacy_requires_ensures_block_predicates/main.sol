module programs.legacy_requires_ensures_block_predicates

@entry
public function launch() -> Int64 effects { pure }
requires { if true { 1 + 1 == 2 } else { false } }
ensures { result == 42 } {
    let value = 40
    return value + 2
}
