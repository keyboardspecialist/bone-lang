module programs.for_rejected.range_as_an_argument

function first(x: Int64) -> Int64 effects { pure } { return x }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return first(0 .. a)
}
