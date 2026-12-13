module programs.bool_values_as_data

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let both = a > 0 && b > 0
    let either = a > 0 || b > 0
    let neither = !either
    var result = 0
    if both { result += 1 } else { () }
    if either { result += 10 } else { () }
    if neither { result += 100 } else { () }
    return result
}
