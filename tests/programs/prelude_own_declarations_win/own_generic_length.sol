module programs.prelude_own_declarations_win.own_generic_length

function length<T>(items: List<T>) -> Int64 effects { pure } {
    return 1000
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return length([n, n, n])
}
