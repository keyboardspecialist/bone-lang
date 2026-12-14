module programs.text_rejected_operands.length_of_int

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return length(value)
}
