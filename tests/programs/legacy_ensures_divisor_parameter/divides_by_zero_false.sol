module programs.legacy_ensures_divisor_parameter.divides_by_zero_false
function checked(v: Int64, divisor: Int64) -> Int64 effects { pure }
ensures { result / divisor > 0 } {
    if v > 0 { return v } else { return -1 }
}
@entry
public function eval_false() -> Int64 effects { pure } { return checked(-4, 0) }
