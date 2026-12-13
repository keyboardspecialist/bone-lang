module programs.legacy_ensures_divisor_parameter.false_positive_divisor
function checked(v: Int64, divisor: Int64) -> Int64 effects { pure }
ensures { result / divisor > 0 } {
    if v > 0 { return v } else { return -1 }
}
@entry
public function false_false() -> Int64 effects { pure } { return checked(-4, 1) }
