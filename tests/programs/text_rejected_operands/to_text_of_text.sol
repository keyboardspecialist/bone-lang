module programs.text_rejected_operands.to_text_of_text

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let text = to_text("1")
    return 0
}
