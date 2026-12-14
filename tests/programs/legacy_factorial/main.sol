module programs.legacy_factorial

function fact(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n == 0 { return 1 } else { return n * fact(n - 1) }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return fact(n)
}
