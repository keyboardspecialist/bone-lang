module programs.prelude_local_names_shadow.call_before_variable_named_length

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n]
    let before = length(xs)
    let length = 5
    return before * 10 + length
}
