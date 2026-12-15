module programs.for_rejected.for_in_requires

function total(xs: List<Int64>) -> Int64 effects { pure }
requires { for x in xs { } }
{
    return 0
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return total([a])
}
