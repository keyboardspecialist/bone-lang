module programs.prelude_local_names_shadow.loop_variable_named_keys_then_called

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    var total = 0
    for keys in [1, 2] {
        total += length(keys(m))
    }
    return total
}
