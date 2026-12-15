module programs.for_rejected.while_without_decreases_inside_for

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var n = 0
    for x in 0 .. 3 {
        while n < 10 { n += 1 }
    }
    return n
}
