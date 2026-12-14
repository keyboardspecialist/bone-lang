module programs.index_rejected.element_as_inout

function bump(x: inout Int64) -> () effects { pure } { x += 1 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var xs = [a, 2]
    bump(inout xs[0])
    return xs[0]
}
