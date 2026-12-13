module programs.bool_not

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let positive = a > 0
    if !positive { return 0 } else { return 1 }
}
