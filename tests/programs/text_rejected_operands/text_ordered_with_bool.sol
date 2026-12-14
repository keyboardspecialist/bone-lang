module programs.text_rejected_operands.text_ordered_with_bool

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    if "a" < true { return 1 }
    return 0
}
