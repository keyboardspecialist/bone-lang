module programs.text_rejected_operands.text_times_int

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let repeated = "ab" * 2
    return 0
}
