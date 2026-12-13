module programs.bool_equality

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let left = a > 0
    let right = b > 0
    var result = 0
    if left == right { result += 1 } else { () }
    if left != right { result += 10 } else { () }
    if left == true { result += 100 } else { () }
    if (a == b) == (b == a) { result += 1000 } else { () }
    return result
}
