module programs.legacy_constant_remainder_negative

@entry
public function launch() -> Int64 effects { pure } {
    return -9 % 4
}
