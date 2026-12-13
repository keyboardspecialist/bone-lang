module programs.control_if_value

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let larger = if a > b { a } else { b }
    let sign = if larger > 0 { 1 } else { if larger == 0 { 0 } else { 0 - 1 } }
    return larger * 10 + sign
}
