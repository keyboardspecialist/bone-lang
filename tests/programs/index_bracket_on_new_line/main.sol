module programs.index_bracket_on_new_line

// The `[` of an index must be on the same line as what it indexes: on a new
// line it starts a list literal, here an unused expression statement.

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [10, 20, 30]
    let whole = xs
    [a]
    let element = xs[a]
    return length(whole) * 100 + element
}
