module programs.bool_and_short_circuit

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    if b != 0 && a / b > 1 { return 1 } else { return 0 }
}
