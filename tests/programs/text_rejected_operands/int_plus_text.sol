module programs.text_rejected_operands.int_plus_text

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let joined = value + "a"
    return 0
}
