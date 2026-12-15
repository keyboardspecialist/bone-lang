module programs.list_shadowed_names.own_length_on_list

function length(n: Int64) -> Int64 effects { pure } { return n * 2 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [1, 2, 3]
    return length(xs)
}
