module programs.entry_one_parameter

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return value * value
}
