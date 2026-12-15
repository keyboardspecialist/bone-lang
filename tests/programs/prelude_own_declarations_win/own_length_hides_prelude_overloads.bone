module programs.prelude_own_declarations_win.own_length_hides_prelude_overloads

function length(value: Int64) -> Int64 effects { pure } {
    return 1
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n]
    return length(xs)
}
