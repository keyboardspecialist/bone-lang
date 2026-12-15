module programs.map_rejected.entry_as_borrow_argument

function look(value: borrow Int64) -> Int64 effects { pure } {
    return value
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = ["a": n]
    return look(m["a"])
}
