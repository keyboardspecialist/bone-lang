module programs.legacy_constant_add.overflow

@entry
public function launch() -> Int64 effects { pure } {
    return 9223372036854775807 + 1
}
