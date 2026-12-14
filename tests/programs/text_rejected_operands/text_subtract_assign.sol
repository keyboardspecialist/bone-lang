module programs.text_rejected_operands.text_subtract_assign

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    var text = "abc"
    text -= "c"
    return 0
}
