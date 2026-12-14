module programs.list_shadowed_names.keyword_like_loop_names

// A loop variable may itself be called in, all, any, count or sum.

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var total = 0
    for in in [1, 2] { total += in * 10000 }
    for all in [a] { total += all * 1000 }
    for any in 0 .. 2 { total += any * 100 }
    for count in [[a]] { total += length(count) * 10 }
    for sum in [a] { total += sum }
    return total
}
