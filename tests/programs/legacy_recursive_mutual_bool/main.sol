module programs.legacy_recursive_mutual_bool

function leaf() -> () effects { pure } {
    return ()
}

public function odd(n: Int64, value: Bool) -> Bool effects { pure } decreases { n } {
    if n == 0 {
        leaf()
        return value
    } else { return even(n - 1, !value) }
}

function even(n: Int64, value: Bool) -> Bool effects { pure } decreases { n } {
    if n == 0 {
        leaf()
        return value
    } else { return odd(n - 1, !value) }
}

function bridge(n: Int64) -> Bool effects { pure } {
    return even(n, true)
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if bridge(n) { return 40 } else { return 41 }
}
