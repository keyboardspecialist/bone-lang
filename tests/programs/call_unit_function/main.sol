module programs.call_unit_function

function ignore(value: Int64) -> () effects { pure } {
    let unused = value
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let nothing = ignore(a)
    ignore(b)
    if nothing == () { return a + b } else { return 0 }
}
