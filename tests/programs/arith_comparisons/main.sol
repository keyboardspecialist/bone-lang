module programs.arith_comparisons

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var flags = 0
    if a < b { flags += 1 } else { () }
    if a <= b { flags += 10 } else { () }
    if a > b { flags += 100 } else { () }
    if a >= b { flags += 1000 } else { () }
    if a == b { flags += 10000 } else { () }
    if a != b { flags += 100000 } else { () }
    return flags
}
