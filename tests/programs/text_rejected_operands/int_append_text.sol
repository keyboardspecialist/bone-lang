module programs.text_rejected_operands.int_append_text

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    var total = value
    total += "1"
    return 0
}
