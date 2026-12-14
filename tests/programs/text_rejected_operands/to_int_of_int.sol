module programs.text_rejected_operands.to_int_of_int

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return match to_int(value) {
        some(parsed) => parsed
        none => 0
    }
}
