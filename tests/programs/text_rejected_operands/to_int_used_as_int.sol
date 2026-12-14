module programs.text_rejected_operands.to_int_used_as_int

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return to_int("1")
}
