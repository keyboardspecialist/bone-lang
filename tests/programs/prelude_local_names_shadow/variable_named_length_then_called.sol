module programs.prelude_local_names_shadow.variable_named_length_then_called

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n]
    let length = 5
    return length(xs)
}
