module programs.text_rejected_operands.length_two_arguments

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return length("a", "b")
}
