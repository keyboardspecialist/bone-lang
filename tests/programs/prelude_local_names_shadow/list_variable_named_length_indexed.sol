module programs.prelude_local_names_shadow.list_variable_named_length_indexed

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let length = [n, 2 * n]
    return length[1]
}
