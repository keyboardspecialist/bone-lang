module programs.unit_equality

function nothing(value: Int64) -> () effects { pure } {
    ()
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let first = ()
    let second = nothing(a)
    if first == second && !(first != second) { return 1 } else { return 0 }
}
