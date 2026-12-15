module programs.quantifier_rejected.old_of_bound_map_value

function bump(m: inout Map<Text, Int64>) -> () effects { pure }
ensures { all (k, v) in old(m) { m[k] > old(v) } }
{
    for (k, _) in m { m[k] += 1 }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var m = ["a": n]
    bump(inout m)
    return m["a"]
}
