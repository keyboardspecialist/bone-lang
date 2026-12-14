module programs.for_rejected.over_a_function

function next(x: Int64) -> Int64 effects { pure } { return x + 1 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for x in next { }
    return a
}
