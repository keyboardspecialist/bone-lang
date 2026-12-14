module programs.map_rejected.entry_as_inout_argument

function bump(value: inout Int64) -> () effects { pure } {
    value += 1
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var m = ["a": n]
    bump(inout m["a"])
    return m["a"]
}
