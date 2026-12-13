module programs.legacy_ensures_divisor_parameter.negative_over_negative
function checked(v: Int64, divisor: Int64) -> Int64 effects { pure }
ensures { result / divisor > 0 } {
    if v > 0 { return v } else { return -1 }
}
@entry
public function other() -> Int64 effects { pure } { return checked(-4, -1) }
